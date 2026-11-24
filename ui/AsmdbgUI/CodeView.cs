using System.ComponentModel;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Visualizador de codigo (asm/C): numeros de linha, margem de breakpoints, linha atual,
/// marcadores de achados do analisador e realce de sintaxe simples.</summary>
public sealed class CodeView : Control
{
    private readonly record struct EditorSnapshot(string Text, int CaretLine, int CaretColumn, int SelectionStart, int VerticalScroll, int HorizontalScroll);
    private string[] _lines = [];
    private readonly VScrollBar _vbar = new() { Dock = DockStyle.Right };
    private readonly HScrollBar _hbar = new() { Dock = DockStyle.Bottom };
    private readonly ToolTip _tip = new() { AutoPopDelay = 20000, InitialDelay = 300, ReshowDelay = 100 };
    private int _hoverLine = -1;
    private int _lineH = 16;
    private float _charW = 8;
    private bool _isAsm = true;
    private int _caretLine;
    private int _caretColumn;
    private int _selectionStart = -1;
    private bool _dragSelecting;
    private bool _dirty;
    private string _newline = "\n";
    private bool _endsWithNewline;
    private readonly Stack<EditorSnapshot> _undo = new();
    private readonly Stack<EditorSnapshot> _redo = new();

    public event Action<int>? BreakpointToggled;
    public event Action<string>? WordActivated;
    public event Action? ContentChanged;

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
    public bool IsDirty => _dirty;
    public string SourceText => string.Join(_newline, _lines) + (_endsWithNewline ? _newline : "");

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

    protected override bool IsInputKey(Keys keyData)
    {
        return (keyData & Keys.KeyCode) is Keys.Left or Keys.Right or Keys.Up or Keys.Down or Keys.Home or Keys.End or Keys.Tab
            || base.IsInputKey(keyData);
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
        _newline = text.Contains("\r\n", StringComparison.Ordinal) ? "\r\n" : "\n";
        _endsWithNewline = text.EndsWith('\n');
        string normalized = text.Replace("\r\n", "\n");
        _lines = normalized.Split('\n');
        if (_endsWithNewline && _lines.Length > 1) _lines = _lines[..^1];
        _caretLine = _caretColumn = 0;
        _dirty = false;
        _undo.Clear();
        _redo.Clear();
        CodeLines = [.. codeLines];
        UpdateScroll();
        Invalidate();
    }

    public void MarkSaved() => _dirty = false;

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

    private int FlatCaret => _lines.Take(_caretLine).Sum(line => line.Length + 1) + _caretColumn;

    private (int Line, int Column) PositionAt(int x, int y)
    {
        int line = Math.Clamp(LineAt(y) - 1, 0, _lines.Length - 1);
        int col = (int)Math.Round((x - GutterWidth + (int)(_hbar.Value * _charW)) / _charW);
        return (line, Math.Clamp(col, 0, _lines[line].Length));
    }

    private (int Start, int End) Selection
    {
        get
        {
            int caret = FlatCaret;
            return _selectionStart < 0 ? (caret, caret) : (Math.Min(caret, _selectionStart), Math.Max(caret, _selectionStart));
        }
    }

    private void ReplaceSelection(string value)
    {
        var (start, end) = Selection;
        string content = string.Join("\n", _lines) + (_endsWithNewline ? "\n" : "");
        _undo.Push(CaptureSnapshot(content));
        _redo.Clear();
        content = content[..start] + value.Replace("\r\n", "\n") + content[end..];
        _endsWithNewline = content.EndsWith('\n');
        _lines = content.Split('\n');
        int newCaret = start + value.Replace("\r\n", "\n").Length;
        _caretLine = 0;
        _caretColumn = newCaret;
        while (_caretLine < _lines.Length - 1 && _caretColumn > _lines[_caretLine].Length)
        {
            _caretColumn -= _lines[_caretLine].Length + 1;
            _caretLine++;
        }
        _caretColumn = Math.Min(_caretColumn, _lines[_caretLine].Length);
        _selectionStart = -1;
        _dirty = true;
        UpdateScroll();
        ContentChanged?.Invoke();
        Invalidate();
    }

    private EditorSnapshot CaptureSnapshot(string? content = null) => new(
        content ?? (string.Join("\n", _lines) + (_endsWithNewline ? "\n" : "")),
        _caretLine, _caretColumn, _selectionStart, _vbar.Value, _hbar.Value);

    private void RestoreSnapshot(EditorSnapshot snapshot)
    {
        string content = snapshot.Text;
        _endsWithNewline = content.EndsWith('\n');
        _lines = content.Split('\n');
        if (_endsWithNewline && _lines.Length > 1) _lines = _lines[..^1];
        if (_lines.Length == 0) _lines = [""];
        _caretLine = Math.Clamp(snapshot.CaretLine, 0, _lines.Length - 1);
        _caretColumn = Math.Clamp(snapshot.CaretColumn, 0, _lines[_caretLine].Length);
        _selectionStart = snapshot.SelectionStart;
        _dirty = true;
        UpdateScroll();
        _vbar.Value = Math.Clamp(snapshot.VerticalScroll, _vbar.Minimum, Math.Max(_vbar.Minimum, _vbar.Maximum - _vbar.LargeChange + 1));
        _hbar.Value = Math.Clamp(snapshot.HorizontalScroll, _hbar.Minimum, Math.Max(_hbar.Minimum, _hbar.Maximum - _hbar.LargeChange + 1));
        ContentChanged?.Invoke();
        Invalidate();
    }

    private void Undo()
    {
        if (_undo.Count == 0) return;
        _redo.Push(CaptureSnapshot());
        RestoreSnapshot(_undo.Pop());
    }

    private void Redo()
    {
        if (_redo.Count == 0) return;
        _undo.Push(CaptureSnapshot());
        RestoreSnapshot(_redo.Pop());
    }

    protected override void OnKeyPress(KeyPressEventArgs e)
    {
        base.OnKeyPress(e);
        if (char.IsControl(e.KeyChar)) return;
        ReplaceSelection(e.KeyChar.ToString());
        e.Handled = true;
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (e.Control && e.KeyCode == Keys.Z) Undo();
        else if (e.Control && e.KeyCode == Keys.Y) Redo();
        else if (e.Control && e.KeyCode == Keys.A)
        {
            _selectionStart = 0;
            _caretLine = _lines.Length - 1;
            _caretColumn = _lines[^1].Length;
        }
        else if (e.KeyCode == Keys.Back)
        {
            if (_selectionStart < 0 && FlatCaret > 0) _selectionStart = FlatCaret - 1;
            ReplaceSelection("");
        }
        else if (e.KeyCode == Keys.Delete)
        {
            if (_selectionStart < 0 && FlatCaret < SourceText.Length) _selectionStart = FlatCaret + 1;
            ReplaceSelection("");
        }
        else if (e.KeyCode == Keys.Enter) ReplaceSelection("\n");
        else if (e.KeyCode == Keys.Tab) ReplaceSelection("    ");
        else if (e.Control && e.KeyCode == Keys.V)
        {
            if (Clipboard.ContainsText()) ReplaceSelection(Clipboard.GetText());
        }
        else if (e.Control && e.KeyCode == Keys.C)
        {
            var (a, b) = Selection;
            if (b > a) Clipboard.SetText(SourceText.Replace("\r\n", "\n")[a..b]);
        }
        else if (e.Control && e.KeyCode == Keys.X)
        {
            var (a, b) = Selection;
            if (b > a) { Clipboard.SetText(SourceText.Replace("\r\n", "\n")[a..b]); ReplaceSelection(""); }
        }
        else if (e.KeyCode is Keys.Left or Keys.Right or Keys.Up or Keys.Down or Keys.Home or Keys.End)
        {
            if (!e.Shift) _selectionStart = -1;
            switch (e.KeyCode)
            {
                case Keys.Left: if (_caretColumn > 0) _caretColumn--; else if (_caretLine > 0) { _caretLine--; _caretColumn = _lines[_caretLine].Length; } break;
                case Keys.Right: if (_caretColumn < _lines[_caretLine].Length) _caretColumn++; else if (_caretLine < _lines.Length - 1) { _caretLine++; _caretColumn = 0; } break;
                case Keys.Up: _caretLine = Math.Max(0, _caretLine - 1); _caretColumn = Math.Min(_caretColumn, _lines[_caretLine].Length); break;
                case Keys.Down: _caretLine = Math.Min(_lines.Length - 1, _caretLine + 1); _caretColumn = Math.Min(_caretColumn, _lines[_caretLine].Length); break;
                case Keys.Home: _caretColumn = 0; break;
                case Keys.End: _caretColumn = _lines[_caretLine].Length; break;
            }
        }
        else return;
        e.SuppressKeyPress = true;
        ScrollTo(_caretLine + 1);
        Invalidate();
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus();
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length) return;
        if (e.Button == MouseButtons.Left && e.X < GutterWidth) { BreakpointToggled?.Invoke(line); return; }
        var pos = PositionAt(e.X, e.Y);
        _caretLine = pos.Line;
        _caretColumn = pos.Column;
        _selectionStart = (ModifierKeys & Keys.Shift) != 0 ? (_selectionStart < 0 ? FlatCaret : _selectionStart) : -1;
        _dragSelecting = true;
        Capture = true;
        Invalidate();
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (_dragSelecting && e.Button == MouseButtons.Left)
        {
            if (_selectionStart < 0) _selectionStart = FlatCaret;
            var pos = PositionAt(e.X, e.Y);
            _caretLine = pos.Line;
            _caretColumn = pos.Column;
            Invalidate();
        }
        int line = LineAt(e.Y);
        if (line == _hoverLine) return;
        _hoverLine = line;
        _tip.SetToolTip(this, Findings.TryGetValue(line, out var list) ? string.Join("\n", list.Select(f => f.Text)) : null);
    }

    protected override void OnMouseUp(MouseEventArgs e) { _dragSelecting = false; Capture = false; base.OnMouseUp(e); }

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
            {
                g.FillRectangle(Brushes.Silver, gw - 12, y + _lineH / 2 - 1, 3, 3);
            }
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
            int codeX = gw + 4 - (int)(_hbar.Value * _charW);
            var (selStart, selEnd) = Selection;
            int flatStart = _lines.Take(idx).Sum(s => s.Length + 1);
            int lo = Math.Max(selStart, flatStart);
            int hi = Math.Min(selEnd, flatStart + _lines[idx].Length);
            if (hi > lo)
            {
                using var selectionBrush = new SolidBrush(Color.LightSkyBlue);
                g.FillRectangle(selectionBrush, codeX + (int)(lo - flatStart) * _charW, y + 1, (hi - lo) * _charW, _lineH - 2);
            }
            DrawCode(g, _lines[idx].Replace("\t", "    "), codeX, y, flags);
            if (Focused && idx == _caretLine)
            {
                int cx = codeX + (int)Math.Round(_caretColumn * _charW);
                using var caretPen = new Pen(Color.Black);
                g.DrawLine(caretPen, cx, y + 2, cx, y + _lineH - 2);
            }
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
                    else if (Registers.Contains(w)) c = Color.Purple;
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
