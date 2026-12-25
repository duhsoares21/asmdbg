namespace AsmdbgUI;

/// <summary>Linha da dica: texto, codigo (com a cor da linguagem) ou mensagem de erro/aviso.</summary>
public readonly record struct HoverLine(string Text, bool Code, string? Severity);

/// <summary>Dica do mouse no editor (documentacao e erros do language server), filha do CodeView.</summary>
public sealed class HoverTip : Control
{
    private const int MaxLines = 24;
    private readonly List<(HoverLine Line, int Height)> _lines = [];
    private Language _language = Language.Plain;

    public HoverTip()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint, true);
        SetStyle(ControlStyles.Selectable, false);
        Visible = false;
    }

    public string Shown => string.Join("\n", _lines.Select(l => l.Line.Text));

    private const TextFormatFlags Wrap = TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding;

    /// <summary>Mostra perto da posicao (linha e coluna a partir de 0): acima dela, ou abaixo se nao cabe.</summary>
    public void Show(CodeView view, List<HoverLine> lines, int line, int col)
    {
        _language = view.Language;
        int pad = Theme.S(8), limit = Math.Max(Theme.S(160), Math.Min(Theme.S(720), view.ClientSize.Width - Theme.S(40))) - 2 * pad;
        float charWidth = Theme.Measure("MMMMMMMMMM", Theme.Code).Width / 10f;
        int perLine = Math.Max(10, (int)(limit / charWidth)), width = 0, total = 0, room = Math.Max(Theme.S(60), view.ClientSize.Height / 2);
        _lines.Clear();
        foreach (var l in lines)
        {
            // codigo quebra por coluna; o resto, por palavra
            string text = l.Code ? CodeView.ExpandTabs(l.Text) : l.Text;
            var parts = l.Code && text.Length > perLine ? text.Chunk(perLine).Select(c => new string(c)) : [text];
            foreach (string part in parts)
            {
                var size = l.Code ? new Size((int)Math.Ceiling(part.Length * charWidth), Theme.Code.Height)
                    : part.Trim().Length == 0 ? new Size(0, Theme.S(8)) : TextRenderer.MeasureText(part, Theme.UiSmall, new Size(limit, int.MaxValue), Wrap);
                if (_lines.Count >= MaxLines || total + size.Height > room && _lines.Count > 0)
                {
                    _lines.Add((new HoverLine("…", false, null), Theme.UiSmall.Height));
                    total += Theme.UiSmall.Height;
                    goto Place;
                }
                _lines.Add((l with { Text = part }, size.Height));
                total += size.Height;
                width = Math.Max(width, size.Width);
            }
        }
    Place:
        Size = new Size(Math.Min(width, limit) + 2 * pad, total + 2 * Theme.S(6));
        var p = view.PointOf(line, col);
        int y = p.Y - view.LineHeight - Height - 2;
        if (y < 0) y = p.Y + 2;
        Location = new Point(Math.Clamp(p.X, 0, Math.Max(0, view.ClientSize.Width - Width - Theme.S(14))), y);
        Visible = true;
        BringToFront();
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel2);
        using (var border = new Pen(Theme.Line)) g.DrawRectangle(border, 0, 0, Width - 1, Height - 1);
        int x = Theme.S(8), y = Theme.S(6);
        float charWidth = Theme.Measure("MMMMMMMMMM", Theme.Code).Width / 10f;
        foreach (var (l, height) in _lines)
        {
            if (l.Code)
                foreach (var (index, text, color, _) in _language == Language.Asm ? CodeView.Colorize(l.Text, true) : CodeView.Colorize(l.Text, _language, 0))
                    TextRenderer.DrawText(g, text, Theme.Code, new Point(x + (int)Math.Round(charWidth * index), y), color, Theme.TextFlags);
            else TextRenderer.DrawText(g, l.Text, Theme.UiSmall, new Rectangle(x, y, Width - 2 * x, height), l.Severity == null ? Theme.Ink : Theme.SevColor(l.Severity), Wrap);
            y += height;
        }
    }
}
