using System.Text;

namespace AsmdbgUI;

/// <summary>Le a saida de um terminal (UTF-8 com sequencias VT) e aplica na tela. Uma sequencia pode chegar partida em
/// quantos pedacos for; o que nao se conhece e pulado inteiro, sem aparecer como texto.</summary>
internal sealed class TerminalParser(TerminalScreen screen)
{
    private enum State { Text, Escape, EscapeIntermediate, Csi, CsiIgnore, Osc, String, StringEscape }

    private const int MaxParameters = 32, MaxParameter = 65535, MaxOsc = 4096;

    private readonly Decoder _utf8 = Encoding.UTF8.GetDecoder();
    private readonly StringBuilder _osc = new();
    private readonly int[] _parameters = new int[MaxParameters];
    /// <summary>O parametro veio depois de ':' (pertence ao anterior), nao de ';'.</summary>
    private readonly bool[] _isSub = new bool[MaxParameters];
    private readonly bool[] _lineDrawing = new bool[2];
    private char[] _chars = new char[4096];
    private State _state;
    private int _count;
    private char _prefix, _intermediate;
    private bool _inOsc;
    private int _charset;
    private int _lastRune;

    /// <summary>Resposta a uma pergunta do programa (posicao do cursor, tipo do terminal), para mandar como entrada.</summary>
    public Action<string>? Reply { get; set; }
    public Action? Bell { get; set; }

    public void Write(ReadOnlySpan<byte> bytes)
    {
        int needed = _utf8.GetCharCount(bytes, false);
        if (_chars.Length < needed) _chars = new char[needed];
        int n = _utf8.GetChars(bytes, _chars, false);
        Feed(_chars.AsSpan(0, n));
    }

    public void Write(string text) => Feed(text);

    private void Feed(ReadOnlySpan<char> text)
    {
        for (int i = 0; i < text.Length; i++)
        {
            int rune = text[i];
            if (char.IsHighSurrogate(text[i]) && i + 1 < text.Length && char.IsLowSurrogate(text[i + 1]))
                rune = char.ConvertToUtf32(text[i], text[++i]);
            else if (char.IsSurrogate(text[i])) rune = 0xFFFD;
            Next(rune);
        }
    }

    private void Next(int c)
    {
        // textos longos (titulo, DCS) guardam ou pulam tudo ate o terminador
        if (_state is State.Osc or State.String or State.StringEscape) { NextInString(c); return; }
        switch (c)
        {
            case 0x1b: _state = State.Escape; _intermediate = '\0'; return;
            case 0x18 or 0x1a: _state = State.Text; return;
            case < 0x20: Control(c); return;
            case 0x7f: return;
        }
        switch (_state)
        {
            case State.Text: Print(c); break;
            case State.Escape: Escape(c); break;
            case State.EscapeIntermediate:
                if (c < 0x30) { _intermediate = (char)c; break; }
                _state = State.Text;
                EscapeWithIntermediate(c);
                break;
            case State.Csi: CsiByte(c); break;
            case State.CsiIgnore: if (c is >= 0x40 and <= 0x7e) _state = State.Text; break;
        }
    }

    private void NextInString(int c)
    {
        if (_state == State.StringEscape)
        {
            // ESC \ termina; ESC com outra coisa abandona o texto e comeca essa sequencia
            _state = State.Escape;
            _intermediate = '\0';
            if (c == '\\') { _state = State.Text; if (_inOsc) Osc(); }
            else Next(c);
            return;
        }
        if (c == 0x1b) _state = State.StringEscape;
        else if (c is 0x18 or 0x1a) _state = State.Text;
        else if (_inOsc && c == 0x07 || c == 0x9c) { _state = State.Text; if (_inOsc) Osc(); }
        else if (_inOsc && c >= 0x20 && _osc.Length < MaxOsc) _osc.Append(char.ConvertFromUtf32(c));
    }

    private void Print(int c)
    {
        if (c is >= 0x80 and < 0xa0) return;
        if (_lineDrawing[_charset] && c is >= 0x5f and <= 0x7e) c = LineDrawing[c - 0x5f];
        _lastRune = c;
        screen.Print(c);
    }

    private void Control(int c)
    {
        switch (c)
        {
            case 0x07: Bell?.Invoke(); break;
            case 0x08: screen.MoveColumns(-1); break;
            case 0x09: screen.Tab(1); break;
            case 0x0a or 0x0b or 0x0c:
                screen.LineFeed();
                if (screen.NewLineMode) screen.CarriageReturn();
                break;
            case 0x0d: screen.CarriageReturn(); break;
            case 0x0e: _charset = 1; break;
            case 0x0f: _charset = 0; break;
        }
    }

    // ───────────── ESC ─────────────
    private void Escape(int c)
    {
        _state = State.Text;
        switch (c)
        {
            case '[':
                _state = State.Csi;
                _count = 1;
                _parameters[0] = 0;
                _isSub[0] = false;
                _prefix = '\0';
                break;
            case ']': _state = State.Osc; _inOsc = true; _osc.Clear(); break;
            case 'P' or 'X' or '^' or '_': _state = State.String; _inOsc = false; break;
            case >= 0x20 and < 0x30: _state = State.EscapeIntermediate; _intermediate = (char)c; break;
            case '7': screen.SaveCursor(); break;
            case '8': screen.RestoreCursor(); break;
            case 'D': screen.LineFeed(); break;
            case 'E': screen.CarriageReturn(); screen.LineFeed(); break;
            case 'H': screen.SetTab(); break;
            case 'M': screen.ReverseLineFeed(); break;
            case 'Z': SendAttributes(); break;
            case 'c':
                screen.Reset();
                _charset = 0;
                Array.Clear(_lineDrawing);
                break;
        }
    }

    private void EscapeWithIntermediate(int c)
    {
        if (_intermediate is '(' or ')') _lineDrawing[_intermediate - '('] = c == '0';
        else if (_intermediate == '#' && c == '8') screen.FillWithE();
    }

    // ───────────── CSI ─────────────
    private void CsiByte(int c)
    {
        switch (c)
        {
            case >= '0' and <= '9':
                ref int value = ref _parameters[_count - 1];
                value = Math.Min(value * 10 + (c - '0'), MaxParameter);
                break;
            case ';' or ':':
                if (_count == MaxParameters) { _state = State.CsiIgnore; break; }
                _parameters[_count] = 0;
                _isSub[_count++] = c == ':';
                break;
            case >= 0x3c and <= 0x3f: _prefix = (char)c; break;
            case >= 0x20 and < 0x30: _intermediate = (char)c; break;
            case >= 0x40 and <= 0x7e: _state = State.Text; Csi((char)c); break;
            default: _state = State.Text; break;
        }
    }

    private int Parameter(int index) => index < _count ? _parameters[index] : 0;
    /// <summary>Parametro em que 0 ou ausente vale 1.</summary>
    private int Amount(int index = 0) => Math.Max(1, Parameter(index));

    private void Csi(char final)
    {
        switch (_prefix, _intermediate, final)
        {
            case ('\0', '\0', _): PlainCsi(final); break;
            case ('?', '\0', 'h' or 'l'):
                for (int i = 0; i < _count; i++) PrivateMode(_parameters[i], final == 'h');
                break;
            case ('?', '\0', 'J'): screen.EraseScreen(Parameter(0)); break;
            case ('?', '\0', 'K'): screen.EraseLine(Parameter(0)); break;
            case ('?', '\0', 'n') when Parameter(0) == 6:
                Reply?.Invoke($"\x1b[?{screen.ReportedRow + 1};{screen.CursorX + 1}R");
                break;
            case ('>', '\0', 'c'): Reply?.Invoke("\x1b[>0;0;0c"); break;
            case ('?', '$', 'p'): Reply?.Invoke($"\x1b[?{Parameter(0)};{PrivateModeState(Parameter(0))}$y"); break;
            case ('\0', ' ', 'q'): screen.CursorShape = Parameter(0) <= 6 ? Parameter(0) : 0; break;
            case ('\0', '!', 'p'): screen.SoftReset(); break;
        }
    }

    private void PlainCsi(char final)
    {
        switch (final)
        {
            case '@': screen.InsertCells(Amount()); break;
            case 'A': screen.MoveRows(-Amount()); break;
            case 'B' or 'e': screen.MoveRows(Amount()); break;
            case 'C' or 'a': screen.MoveColumns(Amount()); break;
            case 'D': screen.MoveColumns(-Amount()); break;
            case 'E': screen.MoveRows(Amount()); screen.CarriageReturn(); break;
            case 'F': screen.MoveRows(-Amount()); screen.CarriageReturn(); break;
            case 'G' or '`': screen.MoveToColumn(Amount() - 1); break;
            case 'H' or 'f': screen.MoveTo(Amount(1) - 1, Amount() - 1); break;
            case 'I': screen.Tab(Amount()); break;
            case 'J': screen.EraseScreen(Parameter(0)); break;
            case 'K': screen.EraseLine(Parameter(0)); break;
            case 'L': screen.InsertLines(Amount()); break;
            case 'M': screen.DeleteLines(Amount()); break;
            case 'P': screen.DeleteCells(Amount()); break;
            case 'S': screen.ScrollUp(Amount()); break;
            case 'T' when _count == 1: screen.ScrollDown(Amount()); break;
            case 'X': screen.EraseCells(Amount()); break;
            case 'Z': screen.BackTab(Amount()); break;
            case 'b':
                // nunca mais que uma tela: o programa nao pode prender o terminal com um numero grande
                if (_lastRune != 0)
                    for (int i = Math.Min(Amount(), screen.Columns * screen.Rows); i > 0; i--) screen.Print(_lastRune);
                break;
            case 'c' when Parameter(0) == 0: SendAttributes(); break;
            case 'd': screen.MoveToRow(Amount() - 1); break;
            case 'g':
                if (Parameter(0) == 0) screen.ClearTab();
                else if (Parameter(0) == 3) screen.ClearAllTabs();
                break;
            case 'h' or 'l':
                for (int i = 0; i < _count; i++)
                    if (_parameters[i] == 4) screen.InsertMode = final == 'h';
                    else if (_parameters[i] == 20) screen.NewLineMode = final == 'h';
                break;
            case 'm': Colors(); break;
            case 'n':
                if (Parameter(0) == 5) Reply?.Invoke("\x1b[0n");
                else if (Parameter(0) == 6) Reply?.Invoke($"\x1b[{screen.ReportedRow + 1};{screen.CursorX + 1}R");
                break;
            case 'r': screen.SetScrollRegion(Amount() - 1, Parameter(1) == 0 ? screen.Rows - 1 : Parameter(1) - 1); break;
            case 's': screen.SaveCursor(); break;
            case 'u': screen.RestoreCursor(); break;
        }
    }

    /// <summary>VT220 com cores ANSI.</summary>
    private void SendAttributes() => Reply?.Invoke("\x1b[?62;22c");

    private void PrivateMode(int mode, bool on)
    {
        switch (mode)
        {
            case 1: screen.ApplicationCursorKeys = on; break;
            case 5: screen.ReverseScreen = on; break;
            case 6: screen.OriginMode = on; break;
            case 7: screen.AutoWrap = on; break;
            case 25: screen.CursorVisible = on; break;
            case 47 or 1047: screen.UseAlternate(on, clear: mode == 1047); break;
            case 1048: if (on) screen.SaveCursor(); else screen.RestoreCursor(); break;
            case 1049:
                if (on == screen.IsAlternate) break;
                if (on) screen.SaveCursor();
                screen.UseAlternate(on, clear: true);
                if (!on) screen.RestoreCursor();
                break;
            case 1000 or 1002 or 1003:
                if (on) screen.MouseMode = mode;
                else if (screen.MouseMode == mode) screen.MouseMode = 0;
                break;
            case 1004: screen.FocusEvents = on; break;
            case 1006: screen.MouseSgr = on; break;
            case 2004: screen.BracketedPaste = on; break;
            case 9001: screen.Win32Input = on; break;
        }
    }

    /// <summary>DECRQM: 1 ligado, 2 desligado, 0 desconhecido.</summary>
    private int PrivateModeState(int mode)
    {
        bool? on = mode switch
        {
            1 => screen.ApplicationCursorKeys,
            5 => screen.ReverseScreen,
            6 => screen.OriginMode,
            7 => screen.AutoWrap,
            25 => screen.CursorVisible,
            47 or 1047 or 1049 => screen.IsAlternate,
            1000 or 1002 or 1003 => screen.MouseMode == mode,
            1004 => screen.FocusEvents,
            1006 => screen.MouseSgr,
            2004 => screen.BracketedPaste,
            9001 => screen.Win32Input,
            _ => null,
        };
        return on switch { true => 1, false => 2, null => 0 };
    }

    // ───────────── cores (SGR) ─────────────
    private void Colors()
    {
        for (int i = 0; i < _count; i++)
        {
            int p = _parameters[i];
            // subparametros (4:3, 38:2::r:g:b) vao ate o proximo ';'
            int end = i + 1;
            while (end < _count && _isSub[end]) end++;
            switch (p)
            {
                case 0: screen.ResetPen(); break;
                case 1: screen.AddStyle(CellStyle.Bold); break;
                case 2: screen.AddStyle(CellStyle.Faint); break;
                case 3: screen.AddStyle(CellStyle.Italic); break;
                case 4 when end > i + 1 && _parameters[i + 1] == 0: screen.RemoveStyle(CellStyle.Underline); break;
                case 4 or 21: screen.AddStyle(CellStyle.Underline); break;
                case 5 or 6: screen.AddStyle(CellStyle.Blink); break;
                case 7: screen.AddStyle(CellStyle.Inverse); break;
                case 8: screen.AddStyle(CellStyle.Hidden); break;
                case 9: screen.AddStyle(CellStyle.Strike); break;
                case 22: screen.RemoveStyle(CellStyle.Bold | CellStyle.Faint); break;
                case 23: screen.RemoveStyle(CellStyle.Italic); break;
                case 24: screen.RemoveStyle(CellStyle.Underline); break;
                case 25: screen.RemoveStyle(CellStyle.Blink); break;
                case 27: screen.RemoveStyle(CellStyle.Inverse); break;
                case 28: screen.RemoveStyle(CellStyle.Hidden); break;
                case 29: screen.RemoveStyle(CellStyle.Strike); break;
                case >= 30 and <= 37: screen.Fore = TerminalColor.Indexed(p - 30); break;
                case 39: screen.Fore = default; break;
                case >= 40 and <= 47: screen.Back = TerminalColor.Indexed(p - 40); break;
                case 49: screen.Back = default; break;
                case >= 90 and <= 97: screen.Fore = TerminalColor.Indexed(p - 90 + 8); break;
                case >= 100 and <= 107: screen.Back = TerminalColor.Indexed(p - 100 + 8); break;
                case 38 or 48 or 58:
                    var color = ExtendedColor(i, ref end);
                    if (color is not { } known) break;
                    if (p == 38) screen.Fore = known;
                    else if (p == 48) screen.Back = known;
                    break;
            }
            i = end - 1;
        }
    }

    /// <summary>Cor depois de 38, 48 ou 58. Com ';' ela ocupa os parametros seguintes, e `end` anda por eles.</summary>
    private TerminalColor? ExtendedColor(int start, ref int end)
    {
        bool sub = end > start + 1;
        int kind = Parameter(start + 1), first = start + 2;
        int length = kind switch { 5 => 1, 2 => 3, _ => 0 };
        if (sub)
        {
            // 38:2:espaco:r:g:b tem um campo a mais que 38:2:r:g:b
            if (kind == 2 && end - first >= 4) first++;
            if (length == 0 || end - first < length) return null;
        }
        else
        {
            end = Math.Min(_count, first + length);
            if (length == 0 || end < first + length) return null;
        }
        return kind == 5
            ? TerminalColor.Indexed(_parameters[first])
            : TerminalColor.FromRgb(Component(first), Component(first + 1), Component(first + 2));

        int Component(int index) => Math.Min(_parameters[index], 255);
    }

    // ───────────── OSC ─────────────
    private void Osc()
    {
        string text = _osc.ToString();
        int separator = text.IndexOf(';');
        if (separator > 0 && text[..separator] is "0" or "2") screen.Title = text[(separator + 1)..];
    }

    /// <summary>Linhas e simbolos do conjunto grafico do VT100, de '_' a '~'.</summary>
    private const string LineDrawing = " ◆▒␉␌␍␊°±␤␋┘┐┌└┼⎺⎻─⎼⎽├┤┴┬│≤≥π≠£·";
}
