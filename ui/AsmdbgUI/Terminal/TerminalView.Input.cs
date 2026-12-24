using System.Runtime.InteropServices;

namespace AsmdbgUI;

/// <summary>Teclado, mouse, selecao e area de transferencia do terminal.</summary>
internal sealed partial class TerminalView
{
    private readonly System.Windows.Forms.Timer _autoScroll = new() { Interval = 40 }; // arrasto passando da borda
    // selecao: linhas contadas desde o comeco da sessao, para acompanhar o texto quando ele sobe
    private (long Line, int Column) _anchor, _caret;
    private bool _selecting;
    private int _clicks, _wheel;
    private long _lastClick;
    private Point _lastClickAt;
    private int _mouseButton = TerminalKeys.NoButton;
    private Point _mouseCell = new(-1, -1);
    private char _highSurrogate;

    // ───────────── teclado ─────────────
    /// <summary>Teclas que continuam do asmdbg com o terminal em uso; todas as outras vao para o shell.</summary>
    public static bool IsAppKey(Keys keyData)
    {
        bool control = (keyData & Keys.Control) != 0, shift = (keyData & Keys.Shift) != 0, alt = (keyData & Keys.Alt) != 0;
        return (keyData & Keys.KeyCode) switch
        {
            Keys.F5 or Keys.F6 or Keys.F10 or Keys.F11 => !alt,
            Keys.F4 or Keys.Space => alt && !control,       // fechar a janela, menu da janela
            Keys.Enter => alt && shift && !control,         // modo foco
            Keys.F => control && shift && !alt,             // busca no projeto
            Keys.Oemtilde => control && !alt,               // ir e voltar do terminal, novo terminal
            _ => false,
        };
    }

    protected override bool IsInputKey(Keys keyData) => true;
    protected override bool IsInputChar(char charCode) => true;

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (_session == null || e.Handled || IsAppKey(e.KeyData)) return;
        // Alt sozinho abriria o menu da janela
        if (e.KeyCode == Keys.Menu) { e.Handled = true; return; }
        if (RunShortcut(e.KeyData)) { e.Handled = e.SuppressKeyPress = true; return; }
        if (ExitCode != null)
        {
            e.Handled = e.SuppressKeyPress = true;
            if (e.KeyCode == Keys.Enter) CloseRequested?.Invoke();
            return;
        }
        if (!_session.SendKey(e.KeyData)) return;
        e.Handled = e.SuppressKeyPress = true;
        AfterInput();
    }

    protected override void OnKeyPress(KeyPressEventArgs e)
    {
        base.OnKeyPress(e);
        if (_session == null || ExitCode != null) return;
        e.Handled = true;
        // emoji do painel do Windows chega em duas metades
        if (char.IsHighSurrogate(e.KeyChar)) { _highSurrogate = e.KeyChar; return; }
        string text = char.IsLowSurrogate(e.KeyChar) ? $"{_highSurrogate}{e.KeyChar}" : e.KeyChar.ToString();
        _highSurrogate = '\0';
        _session.Send(text);
        AfterInput();
    }

    /// <summary>Digitou: a selecao sai e a tela volta para onde o cursor esta.</summary>
    private void AfterInput()
    {
        bool changed = _top != null || HasSelection;
        _top = null;
        ClearSelection();
        if (changed) ShowChanges();
        else RestartBlink();
    }

    private bool RunShortcut(Keys keyData)
    {
        switch (keyData)
        {
            case Keys.Control | Keys.C when SelectedText.Length > 0: // sem selecao, Ctrl+C e do programa
            case Keys.Control | Keys.Shift | Keys.C:
            case Keys.Control | Keys.Insert:
                CopySelection();
                return true;
            case Keys.Control | Keys.V:
            case Keys.Control | Keys.Shift | Keys.V:
            case Keys.Shift | Keys.Insert:
                PasteClipboard();
                return true;
            case Keys.Shift | Keys.PageUp or Keys.Shift | Keys.PageDown when !_wasAlternate:
                int page = Math.Max(1, GridSize().Height - 1);
                ScrollBy(keyData == (Keys.Shift | Keys.PageUp) ? -page : page);
                return true;
            default:
                return false;
        }
    }

    // ───────────── area de transferencia ─────────────
    public void CopySelection()
    {
        string text = SelectedText;
        if (text.Length == 0) return;
        try { Clipboard.SetText(text); }
        catch (ExternalException) { Status?.Invoke("terminal: a área de transferência está em uso por outro programa"); return; }
        ClearSelection();
        Invalidate();
    }

    public void PasteClipboard()
    {
        string text;
        try { text = Clipboard.ContainsText() ? Clipboard.GetText() : ""; }
        catch (ExternalException) { Status?.Invoke("terminal: a área de transferência está em uso por outro programa"); return; }
        if (text.Length == 0 || _session == null || ExitCode != null) return;
        _session.Paste(text);
        AfterInput();
    }

    // ───────────── selecao ─────────────
    public bool HasSelection => _anchor != _caret;
    private void ClearSelection() => _anchor = _caret;

    public string SelectedText
    {
        get
        {
            if (_session == null) return "";
            lock (_session.Sync)
                return SelectedRange(_session.Screen) is { } r ? _session.Screen.TextBetween(r.Line, r.Column, r.EndLine, r.EndColumn) : "";
        }
    }

    /// <summary>Selecao em indices de linha da tela (a ultima coluna nao entra), ou null se nao ha. Dentro do lock.</summary>
    private (int Line, int Column, int EndLine, int EndColumn)? SelectedRange(TerminalScreen screen)
    {
        if (!HasSelection) return null;
        var (start, end) = _anchor.CompareTo(_caret) < 0 ? (_anchor, _caret) : (_caret, _anchor);
        long dropped = screen.History.Dropped;
        // o que ja saiu do historico, ou foi apagado, nao esta mais selecionado
        if (end.Line < dropped || start.Line - dropped >= screen.LineCount) return null;
        if (start.Line < dropped) start = (dropped, 0);
        if (end.Line - dropped >= screen.LineCount) end = (dropped + screen.LineCount - 1, screen.Columns);
        int first = (int)(start.Line - dropped), last = (int)(end.Line - dropped);
        // caractere de duas colunas entra inteiro
        int from = screen.Line(first)[start.Column].Has(CellStyle.WideTail) ? start.Column - 1 : start.Column;
        int to = end.Column < screen.Columns && screen.Line(last)[end.Column].Has(CellStyle.WideTail) ? end.Column + 1 : end.Column;
        return (first, from, last, to);
    }

    /// <summary>Posicao entre caracteres mais perto do ponto. Dentro do lock.</summary>
    private (long Line, int Column) PositionAt(TerminalScreen screen, Point at)
    {
        int row = Math.Clamp((at.Y - PadY) / _cell.Height, 0, screen.Rows - 1);
        int column = Math.Clamp((at.X - PadX + _cell.Width / 2) / _cell.Width, 0, screen.Columns);
        return (screen.History.Dropped + TopIndex(screen) + row, column);
    }

    private void StartSelection(Point at, bool extend)
    {
        lock (_session!.Sync)
        {
            var screen = _session.Screen;
            _caret = PositionAt(screen, at);
            if (!extend) _anchor = _caret;
            if (_clicks == 2) SelectWord(screen, CellAt(screen, at));
            else if (_clicks == 3) SelectLogicalLine(screen);
        }
        _selecting = _clicks == 1;
        Invalidate();
    }

    private void DragSelection(Point at)
    {
        if (!_selecting || _session == null) return;
        int beyond = at.Y < PadY ? -1 : at.Y >= PadY + GridSize().Height * _cell.Height ? 1 : 0;
        if (beyond != 0) ScrollBy(beyond);
        _autoScroll.Enabled = beyond != 0;
        lock (_session.Sync) _caret = PositionAt(_session.Screen, at);
        Invalidate();
    }

    private void SelectWord(TerminalScreen screen, Point cell)
    {
        long line = screen.History.Dropped + TopIndex(screen) + cell.Y;
        var cells = screen.Line(TopIndex(screen) + cell.Y);
        static bool IsWord(in TerminalCell c) => c.Has(CellStyle.WideTail) || c.Rune > ' ' && !"\"'`()[]{}<>|;,".Contains((char)Math.Min(c.Rune, char.MaxValue));
        if (!IsWord(cells[cell.X])) return;
        int from = cell.X, to = cell.X + 1;
        while (from > 0 && IsWord(cells[from - 1])) from--;
        while (to < screen.Columns && IsWord(cells[to])) to++;
        (_anchor, _caret) = ((line, from), (line, to));
    }

    /// <summary>A linha inteira, com as partes que quebraram por causa da largura.</summary>
    private void SelectLogicalLine(TerminalScreen screen)
    {
        long dropped = screen.History.Dropped;
        int first = (int)(_caret.Line - dropped), last = first;
        while (first > 0 && screen.Line(first - 1).Wrapped) first--;
        while (last < screen.LineCount - 1 && screen.Line(last).Wrapped) last++;
        (_anchor, _caret) = ((dropped + first, 0), (dropped + last, screen.Columns));
    }

    public void SelectAll()
    {
        if (_session == null) return;
        lock (_session.Sync)
        {
            long dropped = _session.Screen.History.Dropped;
            (_anchor, _caret) = ((dropped, 0), (dropped + _session.Screen.LineCount - 1, _session.Screen.Columns));
        }
        Invalidate();
    }

    // ───────────── mouse ─────────────
    private Point CellAt(TerminalScreen screen, Point at) => new(
        Math.Clamp((at.X - PadX) / _cell.Width, 0, screen.Columns - 1),
        Math.Clamp((at.Y - PadY) / _cell.Height, 0, screen.Rows - 1));

    /// <summary>Entrega o mouse ao programa, se ele pediu. Com Shift o mouse e sempre do terminal (selecionar).</summary>
    private bool SendMouse(Point at, int button, bool pressed, bool moving)
    {
        if (_session == null || ExitCode != null || (ModifierKeys & Keys.Shift) != 0) return false;
        string? sequence;
        lock (_session.Sync)
        {
            var screen = _session.Screen;
            if (screen.MouseMode == 0 || !screen.MouseSgr) return false;
            var cell = CellAt(screen, at);
            if (moving && cell == _mouseCell) return true;
            _mouseCell = cell;
            sequence = TerminalKeys.Mouse(button, cell.X, cell.Y, pressed, moving, ModifierKeys, screen);
        }
        if (sequence != null) _session.Send(sequence);
        return true;
    }

    private static int ButtonNumber(MouseButtons button) => button switch
    {
        MouseButtons.Left => 0,
        MouseButtons.Middle => 1,
        MouseButtons.Right => 2,
        _ => TerminalKeys.NoButton,
    };

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        Focus();
        if (_session == null) return;
        int button = ButtonNumber(e.Button);
        if (button != TerminalKeys.NoButton && SendMouse(e.Location, button, pressed: true, moving: false)) { _mouseButton = button; return; }
        if (e.Button == MouseButtons.Right) { ShowMenu(e.Location); return; }
        if (e.Button != MouseButtons.Left) return;
        long now = Environment.TickCount64;
        var near = SystemInformation.DoubleClickSize;
        bool again = now - _lastClick <= SystemInformation.DoubleClickTime
            && Math.Abs(e.X - _lastClickAt.X) <= near.Width && Math.Abs(e.Y - _lastClickAt.Y) <= near.Height;
        _clicks = again ? _clicks % 3 + 1 : 1;
        (_lastClick, _lastClickAt) = (now, e.Location);
        StartSelection(e.Location, extend: _clicks == 1 && (ModifierKeys & Keys.Shift) != 0);
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        if (_selecting) DragSelection(e.Location);
        else SendMouse(e.Location, _mouseButton, pressed: false, moving: true);
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        _selecting = false;
        _autoScroll.Stop();
        if (_mouseButton == TerminalKeys.NoButton) return;
        SendMouse(e.Location, _mouseButton, pressed: false, moving: false);
        _mouseButton = TerminalKeys.NoButton;
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        base.OnMouseWheel(e);
        if (_session == null) return;
        // touchpad manda fracoes de um passo da roda
        _wheel += e.Delta;
        int steps = _wheel / SystemInformation.MouseWheelScrollDelta;
        _wheel -= steps * SystemInformation.MouseWheelScrollDelta;
        for (int i = 0; i < Math.Abs(steps); i++) WheelStep(e.Location, up: steps > 0);
    }

    private void WheelStep(Point at, bool up)
    {
        if (SendMouse(at, up ? TerminalKeys.WheelUp : TerminalKeys.WheelDown, pressed: true, moving: false)) return;
        int lines = SystemInformation.MouseWheelScrollLines is > 0 and var n ? n : Math.Max(1, GridSize().Height - 1);
        // programa de tela cheia que nao le o mouse (less, por exemplo): a roda vira setas
        if (_wasAlternate && ExitCode == null)
            for (int i = 0; i < lines; i++) _session!.SendKey(up ? Keys.Up : Keys.Down);
        else ScrollBy(up ? -lines : lines);
    }

    public ContextMenuStrip BuildMenu()
    {
        var menu = Theme.MakeMenu();
        void Item(string text, string keys, bool enabled, Action act)
        {
            var item = new ToolStripMenuItem(text) { ShortcutKeyDisplayString = keys, Enabled = enabled };
            item.Click += (_, _) => act();
            menu.Items.Add(item);
        }
        Item("Copiar", "Ctrl+C", HasSelection, CopySelection);
        Item("Colar", "Ctrl+V", ExitCode == null, PasteClipboard);
        Item("Selecionar tudo", "", true, SelectAll);
        menu.Items.Add(new ToolStripSeparator());
        Item("Fechar este terminal", "", true, () => CloseRequested?.Invoke());
        return menu;
    }

    private void ShowMenu(Point at)
    {
        var menu = BuildMenu();
        // fechar o terminal pelo menu descarta este controle antes do Closed
        menu.Closed += (_, _) => Post(menu.Dispose);
        menu.Show(this, at);
    }
}
