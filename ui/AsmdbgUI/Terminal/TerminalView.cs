using System.ComponentModel;
using System.Text;

namespace AsmdbgUI;

/// <summary>Um terminal na tela: desenha a <see cref="TerminalScreen"/> da sessao, com historico, selecao e cursor.
/// Teclado e mouse ficam em TerminalView.Input.cs.</summary>
internal sealed partial class TerminalView : NeonControl
{
    private readonly NeonScrollBar _scroll = new(vertical: true);
    private readonly System.Windows.Forms.Timer _frame = new() { Interval = 15 };    // junta as mudancas da saida
    private readonly System.Windows.Forms.Timer _resize = new() { Interval = 80 };   // espera a janela parar de mudar
    private readonly System.Windows.Forms.Timer _blink = new() { Interval = 530 };
    private readonly Size _cell;
    private TerminalSession? _session;
    private int _framePending;
    private bool _cursorOn = true, _wasAlternate;
    /// <summary>Primeira linha mostrada, contada desde o comeco da sessao; null = acompanha o fim.</summary>
    private long? _top;

    public TerminalView(TerminalShell shell, string folder)
    {
        (Shell, Folder) = (shell, folder);
        SetStyle(ControlStyles.Selectable, true);
        TabStop = true;
        Cursor = Cursors.IBeam;
        var ten = Theme.Measure("MMMMMMMMMM", Theme.Code);
        _cell = new Size(Math.Max(1, ten.Width / 10), Math.Max(1, ten.Height));
        _scroll.Cursor = Cursors.Default;
        _scroll.Scroll += (_, _) => ScrollTo(_scroll.Value);
        Controls.Add(_scroll);
        _frame.Tick += (_, _) => { _frame.Stop(); Interlocked.Exchange(ref _framePending, 0); ShowChanges(); };
        _resize.Tick += (_, _) => { _resize.Stop(); ApplySize(); };
        _blink.Tick += (_, _) => { _cursorOn = !_cursorOn; InvalidateCursor(); };
        _autoScroll.Tick += (_, _) => DragSelection(PointToClient(MousePosition));
    }

    public TerminalShell Shell { get; }
    public string Folder { get; }
    /// <summary>Codigo de saida do shell, ou null enquanto ele roda.</summary>
    public int? ExitCode { get; private set; }
    internal TerminalSession? Session => _session;

    /// <summary>O shell terminou (na thread da janela).</summary>
    public event Action? Exited;
    /// <summary>O usuario pediu para fechar este terminal.</summary>
    public event Action? CloseRequested;
    /// <summary>Texto para a barra de status.</summary>
    public event Action<string>? Status;

    /// <summary>Abre o shell no tamanho atual do controle. Lanca <see cref="Win32Exception"/> se ele nao abre.</summary>
    public void Start()
    {
        _ = Handle; // os eventos da sessao chegam por BeginInvoke
        var grid = GridSize();
        _session = new TerminalSession(Shell.CommandLine, Folder, grid.Width, grid.Height);
        _session.Changed += () => { if (Interlocked.Exchange(ref _framePending, 1) == 0) Post(_frame.Start); };
        _session.Exited += code => Post(() => { ExitCode = code; _blink.Stop(); PerformLayout(); ShowChanges(); Exited?.Invoke(); });
        _session.Begin();
    }

    private void Post(Action action)
    {
        try { BeginInvoke(action); }
        catch (InvalidOperationException) { } // o controle fechou
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing)
        {
            _session?.Dispose();
            foreach (var timer in new[] { _frame, _resize, _blink, _autoScroll }) timer.Dispose();
        }
        base.Dispose(disposing);
    }

    // ───────────── tamanho e rolagem ─────────────
    private static int PadX => Theme.S(10);
    private static int PadY => Theme.S(5);
    private int FooterHeight => ExitCode == null ? 0 : Theme.S(28);

    /// <summary>Colunas e linhas que cabem.</summary>
    private Size GridSize() => new(
        Math.Max(2, (Width - _scroll.Width - 2 * PadX) / _cell.Width),
        Math.Max(1, (Height - FooterHeight - 2 * PadY) / _cell.Height));

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_scroll == null) return; // chamado pelo construtor base
        _scroll.Bounds = new Rectangle(Width - _scroll.Width, 0, _scroll.Width, Math.Max(0, Height - FooterHeight));
        if (_session == null) return;
        _resize.Stop();
        _resize.Start();
    }

    private void ApplySize()
    {
        // minimizada, a janela tem um tamanho que nao e o do usuario: as linhas seriam quebradas a toa
        if (_session == null || FindForm() is { WindowState: FormWindowState.Minimized }) return;
        var grid = GridSize();
        lock (_session.Sync)
        {
            if (_session.Screen.Columns == grid.Width && _session.Screen.Rows == grid.Height) return;
            ClearSelection();
        }
        _session.Resize(grid.Width, grid.Height);
        ShowChanges();
    }

    /// <summary>Indice da primeira linha mostrada. Dentro do lock da sessao.</summary>
    private int TopIndex(TerminalScreen screen)
    {
        int last = screen.LineCount - screen.Rows;
        return _top is { } top ? (int)Math.Clamp(top - screen.History.Dropped, 0, last) : last;
    }

    private void ScrollTo(int index)
    {
        if (_session == null) return;
        lock (_session.Sync)
        {
            var screen = _session.Screen;
            int last = screen.LineCount - screen.Rows;
            _top = index >= last ? null : screen.History.Dropped + Math.Max(0, index);
        }
        ShowChanges();
    }

    private void ScrollBy(int lines)
    {
        if (_session == null) return;
        int top;
        lock (_session.Sync) top = TopIndex(_session.Screen);
        ScrollTo(top + lines);
    }

    /// <summary>Atualiza a barra de rolagem e redesenha.</summary>
    private void ShowChanges()
    {
        if (_session == null || IsDisposed) return;
        lock (_session.Sync)
        {
            var screen = _session.Screen;
            if (screen.IsAlternate != _wasAlternate)
            {
                // a outra tela tem outras linhas
                _wasAlternate = screen.IsAlternate;
                _top = null;
                ClearSelection();
            }
            _scroll.Maximum = screen.LineCount - 1;
            _scroll.LargeChange = screen.Rows;
            _scroll.Value = TopIndex(screen);
        }
        RestartBlink();
        Invalidate();
    }

    // ───────────── cursor ─────────────
    private void RestartBlink()
    {
        _cursorOn = true;
        _blink.Stop();
        if (Focused && Theme.Motion && ExitCode == null) _blink.Start();
    }

    private void InvalidateCursor()
    {
        if (_session == null) return;
        Rectangle area;
        lock (_session.Sync)
        {
            var screen = _session.Screen;
            area = CellBounds(screen.CursorX, screen.LineCount - screen.Rows + screen.CursorY - TopIndex(screen));
        }
        area.Width *= 2; // caractere de duas colunas
        Invalidate(area);
    }

    protected override void OnGotFocus(EventArgs e)
    {
        base.OnGotFocus(e);
        RestartBlink();
        InvalidateCursor();
        _session?.SendFocus(true);
    }

    protected override void OnLostFocus(EventArgs e)
    {
        base.OnLostFocus(e);
        RestartBlink();
        InvalidateCursor();
        _session?.SendFocus(false);
    }

    // ───────────── desenho ─────────────
    private Rectangle CellBounds(int column, int row) =>
        new(PadX + column * _cell.Width, PadY + row * _cell.Height, _cell.Width, _cell.Height);

    /// <summary>Como uma celula aparece, com inverso, selecao e contraste ja aplicados.</summary>
    private readonly record struct Look(Color Fore, Color Back, CellStyle Style);

    private static Look LookOf(in TerminalCell cell, bool selected, bool reverse)
    {
        var fore = TerminalColors.Of(cell.Fore, Theme.Ink);
        var back = TerminalColors.Of(cell.Back, Theme.Panel);
        if (cell.Has(CellStyle.Inverse) != reverse) (fore, back) = (back, fore);
        if (selected) back = Theme.Mix(back, Theme.Acc2, 0.3f);
        // molduras e blocos sao desenho, nao texto: ficam na cor pedida
        if (cell.Rune is not (>= 0x2500 and <= 0x259f or >= 0xe0a0 and <= 0xe0d7)) fore = TerminalColors.Readable(fore, back);
        if (cell.Has(CellStyle.Faint)) fore = Theme.Mix(fore, back, 0.35f);
        return new Look(fore, back, cell.Style & (CellStyle.Bold | CellStyle.Italic | CellStyle.Underline | CellStyle.Strike | CellStyle.Hidden));
    }

    /// <summary>Caractere que a fonte do terminal tem, com a largura de uma coluna: pode ser desenhado junto com os
    /// vizinhos. Os outros podem vir de outra fonte e vao um a um, para nao empurrar a linha.</summary>
    private static bool IsPlain(in TerminalCell cell) => cell.Marks == null && cell.Rune is 0 or (>= 0x20 and < 0x7f) or (>= 0xa1 and < 0x180);

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        if (_session == null) return;
        lock (_session.Sync)
        {
            var screen = _session.Screen;
            int top = TopIndex(screen), first = Math.Max(0, (e.ClipRectangle.Top - PadY) / _cell.Height);
            int last = Math.Min(screen.Rows - 1, (e.ClipRectangle.Bottom - PadY) / _cell.Height);
            var selection = SelectedRange(screen);
            for (int row = first; row <= last; row++) PaintLine(g, screen, top + row, row, selection);
            PaintCursor(g, screen, top);
        }
        if (ExitCode is { } code) PaintFooter(g, code);
    }

    private void PaintLine(Graphics g, TerminalScreen screen, int index, int row, (int Line, int Column, int EndLine, int EndColumn)? selection)
    {
        var line = screen.Line(index);
        int from = int.MaxValue, to = 0; // colunas selecionadas
        if (selection is { } s && index >= s.Line && index <= s.EndLine)
        {
            from = index == s.Line ? s.Column : 0;
            to = index < s.EndLine ? screen.Columns : s.EndColumn;
        }
        var looks = new Look[screen.Columns];
        for (int x = 0; x < looks.Length; x++) looks[x] = LookOf(line[x], x >= from && x < to, screen.ReverseScreen);

        for (int x = 0; x < looks.Length;)
        {
            int start = x;
            while (x < looks.Length && looks[x].Back == looks[start].Back) x++;
            if (looks[start].Back.ToArgb() == Theme.Panel.ToArgb()) continue;
            using var brush = new SolidBrush(looks[start].Back);
            var area = CellBounds(start, row);
            g.FillRectangle(brush, area with { Width = (x - start) * _cell.Width });
        }

        var text = new StringBuilder();
        for (int x = 0; x < looks.Length;)
        {
            int start = x;
            var cell = line[x];
            text.Clear();
            if (IsPlain(cell))
                for (; x < looks.Length && looks[x] == looks[start] && IsPlain(line[x]); x++)
                    text.Append(line[x].Rune == 0 ? ' ' : (char)line[x].Rune);
            else
            {
                text.Append(char.ConvertFromUtf32(cell.Rune)).Append(cell.Marks);
                x += cell.Has(CellStyle.Wide) ? 2 : 1;
            }
            PaintText(g, text.ToString(), looks[start], CellBounds(start, row) with { Width = (x - start) * _cell.Width });
        }
    }

    private static void PaintText(Graphics g, string text, Look look, Rectangle area)
    {
        if ((look.Style & CellStyle.Hidden) != 0) return;
        if (!string.IsNullOrWhiteSpace(text))
        {
            var font = (look.Style & CellStyle.Bold) != 0 ? Theme.CodeBold : (look.Style & CellStyle.Italic) != 0 ? Theme.CodeItalic : Theme.Code;
            Theme.Text(g, text, font, look.Fore, area.X, area.Y);
        }
        if ((look.Style & (CellStyle.Underline | CellStyle.Strike)) == 0) return;
        using var pen = new Pen(look.Fore, Math.Max(1, Theme.S(1)));
        if ((look.Style & CellStyle.Underline) != 0) g.DrawLine(pen, area.X, area.Bottom - Theme.S(2), area.Right - 1, area.Bottom - Theme.S(2));
        if ((look.Style & CellStyle.Strike) != 0) g.DrawLine(pen, area.X, area.Y + area.Height / 2, area.Right - 1, area.Y + area.Height / 2);
    }

    private void PaintCursor(Graphics g, TerminalScreen screen, int top)
    {
        int row = screen.LineCount - screen.Rows + screen.CursorY - top;
        if (!screen.CursorVisible || ExitCode != null || row >= screen.Rows) return;
        var cell = screen.ScreenLine(screen.CursorY)[screen.CursorX];
        var area = CellBounds(screen.CursorX, row);
        if (cell.Has(CellStyle.Wide)) area.Width *= 2;
        if (!Focused)
        {
            using var pen = new Pen(Theme.Dim);
            g.DrawRectangle(pen, area.X, area.Y, area.Width - 1, area.Height - 1);
            return;
        }
        if (!_cursorOn) return;
        using var brush = new SolidBrush(Theme.Acc2);
        switch (screen.CursorShape)
        {
            case 1 or 2:
                g.FillRectangle(brush, area);
                if (cell.Rune != 0 && !cell.Has(CellStyle.Hidden))
                    Theme.Text(g, char.ConvertFromUtf32(cell.Rune) + cell.Marks, Theme.Code, TerminalColors.Readable(Theme.Panel, Theme.Acc2), area.X, area.Y);
                break;
            case 3 or 4:
                g.FillRectangle(brush, area.X, area.Bottom - Theme.S(2), area.Width, Theme.S(2));
                break;
            default:
                g.FillRectangle(brush, area.X, area.Y, Theme.S(2), area.Height);
                break;
        }
    }

    /// <summary>Texto do rodape depois que o shell terminou.</summary>
    internal static string ExitText(int code) =>
        $"O shell terminou (código {(code < 0 ? $"0x{code:X8}" : code)}) · Enter fecha este terminal";

    private void PaintFooter(Graphics g, int code)
    {
        var area = new Rectangle(0, Height - FooterHeight, Width, FooterHeight);
        using (var brush = new SolidBrush(Theme.Panel2)) g.FillRectangle(brush, area);
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 0, area.Y, area.Right, area.Y);
        Theme.Text(g, ExitText(code), Theme.UiSmall, code == 0 ? Theme.Mut : Theme.Warn, Rectangle.Inflate(area, -PadX, 0));
    }
}
