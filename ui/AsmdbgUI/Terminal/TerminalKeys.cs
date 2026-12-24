using System.Runtime.InteropServices;
using System.Text;

namespace AsmdbgUI;

/// <summary>O que o terminal manda ao programa quando se tecla, cola ou usa o mouse.</summary>
internal static class TerminalKeys
{
    /// <summary>Sequencia da tecla, ou null se ela so produz texto (letras, acentos, AltGr): esse texto vem pronto do
    /// WinForms, no KeyPress.</summary>
    public static string? Encode(Keys keyData, TerminalScreen screen)
    {
        var key = keyData & Keys.KeyCode;
        bool shift = (keyData & Keys.Shift) != 0, alt = (keyData & Keys.Alt) != 0, control = (keyData & Keys.Control) != 0;
        bool letter = key is >= Keys.A and <= Keys.Z, digit = key is >= Keys.D0 and <= Keys.D9;

        if (letter || digit || key == Keys.Space)
        {
            // Ctrl+Alt e o AltGr de muitos teclados: o que sai dele e texto
            if (control == alt || digit && (control || shift)) return null;
        }
        else if (!IsSpecial(key)) return null;
        return screen.Win32Input ? Win32(key, shift, alt, control) : Vt(key, shift, alt, control, screen.ApplicationCursorKeys);
    }

    private static bool IsSpecial(Keys key) =>
        key is Keys.Enter or Keys.Tab or Keys.Back or Keys.Escape or (>= Keys.F1 and <= Keys.F12) || IsNavigation(key);

    private static bool IsNavigation(Keys key) => key is Keys.Up or Keys.Down or Keys.Left or Keys.Right or Keys.Home or Keys.End
        or Keys.PageUp or Keys.PageDown or Keys.Insert or Keys.Delete;

    /// <summary>Caractere que a tecla gera num console do Windows (0 nas de navegacao e de funcao).</summary>
    private static char CharacterOf(Keys key, bool shift, bool control) => key switch
    {
        Keys.Enter => control ? '\n' : '\r',
        Keys.Tab => '\t',
        Keys.Back => control ? '\x7f' : '\b',
        Keys.Escape => '\x1b',
        Keys.Space => ' ',
        >= Keys.A and <= Keys.Z => (char)((int)key - (control ? 64 : shift ? 0 : -32)),
        >= Keys.D0 and <= Keys.D9 => (char)key,
        _ => '\0',
    };

    /// <summary>ESC [ tecla ; posicao ; caractere ; apertada ; modificadores ; repeticoes _ (os campos do KEY_EVENT_RECORD).
    /// Nao perde combinacoes que o texto nao distingue, como Shift+Enter.</summary>
    private static string Win32(Keys key, bool shift, bool alt, bool control)
    {
        const int leftAlt = 0x02, leftControl = 0x08, shiftDown = 0x10, enhanced = 0x100;
        int state = (alt ? leftAlt : 0) | (control ? leftControl : 0) | (shift ? shiftDown : 0) | (IsNavigation(key) ? enhanced : 0);
        uint scan = MapVirtualKey((uint)key, 0);
        int character = CharacterOf(key, shift, control);
        return $"\x1b[{(int)key};{scan};{character};1;{state};1_\x1b[{(int)key};{scan};{character};0;{state};1_";
    }

    private static string Vt(Keys key, bool shift, bool alt, bool control, bool application)
    {
        int modifiers = 1 + (shift ? 1 : 0) + (alt ? 2 : 0) + (control ? 4 : 0);
        string escape = alt ? "\x1b" : "";
        switch (key)
        {
            case Keys.Up: return Letter('A', application);
            case Keys.Down: return Letter('B', application);
            case Keys.Right: return Letter('C', application);
            case Keys.Left: return Letter('D', application);
            case Keys.Home: return Letter('H', application);
            case Keys.End: return Letter('F', application);
            case >= Keys.F1 and <= Keys.F4: return Letter((char)('P' + (key - Keys.F1)), true);
            case >= Keys.F5 and <= Keys.F12: return Number(FunctionNumbers[key - Keys.F5]);
            case Keys.Insert: return Number(2);
            case Keys.Delete: return Number(3);
            case Keys.PageUp: return Number(5);
            case Keys.PageDown: return Number(6);
            case Keys.Enter: return escape + "\r";
            case Keys.Tab: return shift ? "\x1b[Z" : escape + "\t";
            case Keys.Back: return escape + (control ? "\b" : "\x7f");
            case Keys.Escape: return escape + "\x1b";
            case Keys.Space when control: return "\0";
            default: return escape + CharacterOf(key, shift, control);
        }

        string Letter(char final, bool ss3) => modifiers > 1 ? $"\x1b[1;{modifiers}{final}" : (ss3 ? "\x1bO" : "\x1b[") + final;
        string Number(int number) => modifiers > 1 ? $"\x1b[{number};{modifiers}~" : $"\x1b[{number}~";
    }

    private static readonly int[] FunctionNumbers = [15, 17, 18, 19, 20, 21, 23, 24];

    /// <summary>Texto colado. Os caracteres de controle saem (menos tabulacao e quebra de linha): um ESC escondido no
    /// texto copiado viraria um comando do terminal.</summary>
    public static string Paste(string text, TerminalScreen screen)
    {
        var clean = new StringBuilder(text.Length);
        foreach (char c in text.ReplaceLineEndings("\r"))
            if (c is '\t' or '\r' || !char.IsControl(c)) clean.Append(c);
        return screen.BracketedPaste ? $"\x1b[200~{clean}\x1b[201~" : clean.ToString();
    }

    public const int WheelUp = 64, WheelDown = 65, NoButton = 3;

    /// <summary>Evento de mouse no formato SGR, ou null se o programa nao pediu. Botoes: 0 esquerdo, 1 do meio, 2 direito.</summary>
    public static string? Mouse(int button, int column, int row, bool pressed, bool moving, Keys modifiers, TerminalScreen screen)
    {
        if (screen.MouseMode == 0 || !screen.MouseSgr) return null;
        if (moving && (screen.MouseMode == 1000 || screen.MouseMode == 1002 && button == NoButton)) return null;
        int code = button + (moving ? 32 : 0) + ((modifiers & Keys.Shift) != 0 ? 4 : 0) + ((modifiers & Keys.Alt) != 0 ? 8 : 0)
            + ((modifiers & Keys.Control) != 0 ? 16 : 0);
        return $"\x1b[<{code};{column + 1};{row + 1}{(pressed || moving ? 'M' : 'm')}";
    }

    [DllImport("user32.dll")] private static extern uint MapVirtualKey(uint code, uint kind);
}
