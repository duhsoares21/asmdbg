using System.ComponentModel;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Visualizador de codigo (asm/C): numeros de linha, margem de breakpoints, linha atual,
/// marcadores de achados do analisador e realce de sintaxe simples.</summary>
public sealed class CodeView : Control
{
    private string[] _lines = [];
    private readonly VScrollBar _vbar = new() { Dock = DockStyle.Right };
    private readonly HScrollBar _hbar = new() { Dock = DockStyle.Bottom };
    private readonly ToolTip _tip = new() { AutoPopDelay = 20000, InitialDelay = 300, ReshowDelay = 100 };
    private int _hoverLine = -1;
    private int _lineH = 16;
    private float _charW = 8;
    private bool _isAsm = true;

    public event Action<int>? BreakpointToggled;
    public event Action<string>? WordActivated;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string FilePath { get; private set; } = "";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public HashSet<int> Breakpoints { get; } = [];
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public HashSet<int> CodeLines { get; private set; } = [];
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Dictionary<int, List<(string Severity, string Text)>> Findings { get; } = [];
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int CurrentLine { get; private set; } = -1;
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int MarkedLine { get; private set; } = -1;

    private static readonly Regex Token = new(
        @"(?<com>;.*$)|(?<str>""[^""]*""|'[^']*'|`[^`]*`)|(?<num>\b(?:0x[0-9a-fA-F]+|[0-9][0-9a-fA-F]*h|\d+(?:\.\d+)?)\b)|(?<id>[%.$@?A-Za-z_][\w.$@?#~]*)|(?<other>.)",
        RegexOptions.Compiled);
    private static readonly Regex CToken = new(
        @"(?<com>//.*$)|(?<str>""(?:\\.|[^""\\])*""|'(?:\\.|[^'\\])*')|(?<num>\b\d[\w.]*\b)|(?<id>[#A-Za-z_]\w*)|(?<other>.)",
        RegexOptions.Compiled);
    private static readonly HashSet<string> CKeywords = [
        "int", "char", "void", "float", "double", "bool", "long", "short", "unsigned", "signed", "const", "static",
        "extern", "struct", "typedef", "enum", "union", "return", "if", "else", "for", "while", "do", "switch",
        "case", "break", "continue", "sizeof", "volatile", "inline", "#include", "#define", "#if", "#ifdef",
        "#ifndef", "#endif", "#else", "#elif", "size_t", "uint8_t", "uint32_t", "uint64_t", "int32_t", "NULL"];
    private static readonly HashSet<string> Directives = [
        "section", "segment", "global", "extern", "bits", "default", "db", "dw", "dd", "dq", "dt", "do", "resb",
        "resw", "resd", "resq", "times", "equ", "struc", "endstruc", "istruc", "iend", "at", "align", "rel",
        "byte", "word", "dword", "qword", "oword", "tword", "yword"];
    private static readonly HashSet<string> Registers = BuildRegisters();

    private static HashSet<string> BuildRegisters()
    {
        var r = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var b in new[] { "ax", "bx", "cx", "dx", "si", "di", "sp", "bp" })
        {
            r.Add("r" + b); r.Add("e" + b); r.Add(b);
        }
        foreach (var b in new[] { "al", "ah", "bl", "bh", "cl", "ch", "dl", "dh", "sil", "dil", "spl", "bpl", "rip" }) r.Add(b);
        for (int i = 8; i < 16; i++) { r.Add($"r{i}"); r.Add($"r{i}d"); r.Add($"r{i}w"); r.Add($"r{i}b"); }
        for (int i = 0; i < 32; i++) { r.Add($"xmm{i}"); r.Add($"ymm{i}"); }
        return r;
    }

    public CodeView()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint |
                 ControlStyles.ResizeRedraw | ControlStyles.Selectable, true);
        BackColor = Color.White;
        Font = new Font("Consolas", 10f);
        Controls.Add(_vbar);
        Controls.Add(_hbar);
        _vbar.Scroll += (_, _) => Invalidate();
        _hbar.Scroll += (_, _) => Invalidate();
        Measure();
    }

    private int GutterWidth => (int)(_charW * Math.Max(4, _lines.Length.ToString().Length + 1)) + 34;
    private int VisibleLines => Math.Max(1, (ClientSize.Height - _hbar.Height) / _lineH);

    private void Measure()
    {
        using var g = CreateGraphics();
        var sz = TextRenderer.MeasureText(g, "MMMMMMMMMM", Font, Size.Empty, TextFormatFlags.NoPadding);
        _charW = sz.Width / 10f;
        _lineH = Font.Height + 2;
    }

    protected override void OnFontChanged(EventArgs e) { base.OnFontChanged(e); Measure(); UpdateScroll(); }
    protected override void OnResize(EventArgs e) { base.OnResize(e); UpdateScroll(); }

    public void SetText(string path, string text, IEnumerable<int> codeLines)
    {
        FilePath = path;
        _isAsm = !path.EndsWith(".c", StringComparison.OrdinalIgnoreCase) && !path.EndsWith(".h", StringComparison.OrdinalIgnoreCase);
        _lines = text.Replace("\r\n", "\n").Split('\n');
        CodeLines = [.. codeLines];
        UpdateScroll();
        Invalidate();
    }

    public void SetCurrentLine(int line, bool scroll = true)
    {
        CurrentLine = line;
        if (scroll && line > 0) ScrollTo(line);
        Invalidate();
    }

    public void MarkLine(int line)
    {
        MarkedLine = line;
        if (line > 0) ScrollTo(line);
        Invalidate();
    }

    public void ScrollTo(int line)
    {
        int top = _vbar.Value;
        if (line - 1 < top || line - 1 >= top + VisibleLines - 1)
            _vbar.Value = Math.Clamp(line - 1 - VisibleLines / 3, 0, Math.Max(0, _vbar.Maximum - _vbar.LargeChange + 1));
        Invalidate();
    }

    private void UpdateScroll()
    {
        _vbar.Minimum = 0;
        _vbar.LargeChange = Math.Max(1, VisibleLines);
        _vbar.Maximum = Math.Max(0, _lines.Length + _vbar.LargeChange - 2);
        int longest = _lines.Length == 0 ? 0 : _lines.Max(l => l.Replace("\t", "    ").Length);
        int visCols = Math.Max(1, (int)((ClientSize.Width - GutterWidth - _vbar.Width) / _charW));
        _hbar.Minimum = 0;
        _hbar.LargeChange = visCols;
        _hbar.Maximum = Math.Max(0, longest + visCols - 1);
        _hbar.Visible = longest > visCols;
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        if ((ModifierKeys & Keys.Control) != 0)
        {
            float size = Math.Clamp(Font.Size + (e.Delta > 0 ? 1 : -1), 7f, 28f);
            Font = new Font(Font.FontFamily, size);
            return;
        }
        int v = _vbar.Value - Math.Sign(e.Delta) * 3;
        _vbar.Value = Math.Clamp(v, 0, Math.Max(0, _vbar.Maximum - _vbar.LargeChange + 1));
        Invalidate();
    }

    private int LineAt(int y) => y / _lineH + _vbar.Value + 1;

    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus();
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length) return;
        if (e.Button == MouseButtons.Left && e.X < GutterWidth) BreakpointToggled?.Invoke(line);
    }

    protected override void OnMouseDoubleClick(MouseEventArgs e)
    {
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length || e.X < GutterWidth) return;
        int col = (int)((e.X - GutterWidth) / _charW) + _hbar.Value;
        string text = _lines[line - 1].Replace("\t", "    ");
        if (col >= text.Length) return;
        int a = col, b = col;
        static bool W(char c) => char.IsLetterOrDigit(c) || c is '_' or '.' or '@' or '$';
        while (a > 0 && W(text[a - 1])) a--;
        while (b < text.Length && W(text[b])) b++;
        if (b > a) WordActivated?.Invoke(text[a..b]);
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        int line = LineAt(e.Y);
        if (line == _hoverLine) return;
        _hoverLine = line;
        if (Findings.TryGetValue(line, out var list))
            _tip.SetToolTip(this, string.Join("\n", list.Select(f => f.Text)));
        else
            _tip.SetToolTip(this, null);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(BackColor);
        int gw = GutterWidth;
        g.FillRectangle(new SolidBrush(Color.FromArgb(245, 245, 245)), 0, 0, gw, ClientSize.Height);
        int first = _vbar.Value;
        int count = VisibleLines + 1;
        using var numBrush = new SolidBrush(Color.FromArgb(140, 140, 140));
        var flags = TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix | TextFormatFlags.SingleLine;
        for (int k = 0; k < count; k++)
        {
            int idx = first + k;
            if (idx >= _lines.Length) break;
            int line = idx + 1;
            int y = k * _lineH;
            var rowRect = new Rectangle(gw, y, ClientSize.Width - gw, _lineH);
            if (line == CurrentLine) g.FillRectangle(new SolidBrush(Color.FromArgb(255, 241, 168)), rowRect);
            else if (line == MarkedLine) g.FillRectangle(new SolidBrush(Color.FromArgb(220, 235, 255)), rowRect);
            else if (Breakpoints.Contains(line)) g.FillRectangle(new SolidBrush(Color.FromArgb(252, 225, 225)), rowRect);
            // numero da linha
            TextRenderer.DrawText(g, line.ToString(), Font, new Rectangle(18, y, gw - 34, _lineH), numBrush.Color,
                                  flags | TextFormatFlags.Right);
            if (CodeLines.Contains(line))
                g.FillRectangle(Brushes.Silver, gw - 12, y + _lineH / 2 - 1, 3, 3);
            if (Breakpoints.Contains(line))
            {
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
                g.FillEllipse(Brushes.Firebrick, 3, y + 2, _lineH - 5, _lineH - 5);
                g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.None;
            }
            if (Findings.TryGetValue(line, out var fl))
            {
                var color = fl.Any(f => f.Severity == "error") ? Color.Red : Color.DarkOrange;
                using var p = new SolidBrush(color);
                int x0 = gw - 26;
                g.FillPolygon(p, [new Point(x0, y + _lineH - 3), new Point(x0 + 10, y + _lineH - 3), new Point(x0 + 5, y + 3)]);
                using var pen = new Pen(color);
                for (int x = gw + 2; x < ClientSize.Width - _vbar.Width; x += 4)
                    g.DrawLine(pen, x, y + _lineH - 2, x + 2, y + _lineH - 1);
            }
            if (line == CurrentLine)
            {
                int ay = y + _lineH / 2;
                g.FillPolygon(Brushes.Goldenrod, [new Point(gw - 18, ay - 5), new Point(gw - 10, ay), new Point(gw - 18, ay + 5)]);
            }
            DrawCode(g, _lines[idx].Replace("\t", "    "), gw + 4 - (int)(_hbar.Value * _charW), y, flags);
        }
        g.DrawLine(Pens.Gainsboro, gw - 1, 0, gw - 1, ClientSize.Height);
    }

    private void DrawCode(Graphics g, string text, int x, int y, TextFormatFlags flags)
    {
        var rx = _isAsm ? Token : CToken;
        bool firstId = true;
        foreach (Match m in rx.Matches(text))
        {
            Color c = Color.Black;
            if (m.Groups["com"].Success) c = Color.FromArgb(0, 128, 0);
            else if (m.Groups["str"].Success) c = Color.FromArgb(163, 21, 21);
            else if (m.Groups["num"].Success) c = Color.FromArgb(9, 134, 88);
            else if (m.Groups["id"].Success)
            {
                string w = m.Value;
                if (_isAsm)
                {
                    if (w.StartsWith('%') || Directives.Contains(w.ToLowerInvariant())) c = Color.FromArgb(0, 112, 160);
                    else if (Registers.Contains(w)) c = Color.FromArgb(128, 0, 128);
                    else if (firstId && !text[(m.Index + m.Length)..].TrimStart().StartsWith(':')) c = Color.Blue;
                    else if (firstId) c = Color.FromArgb(120, 60, 0);
                    firstId = false;
                }
                else if (CKeywords.Contains(w)) c = Color.Blue;
            }
            if (m.Value.Trim().Length == 0) continue;
            TextRenderer.DrawText(g, m.Value, Font, new Point(x + (int)Math.Round(_charW * m.Index), y + 1), c, flags);
        }
    }
}
