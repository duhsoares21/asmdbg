using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Visualizador/editor de codigo (asm/C): numeros de linha, margem de breakpoints, linha atual com
/// rastro de luz, marcadores de achados, valores de registradores na linha e grade synthwave ao fundo.</summary>
public sealed class CodeView : Control
{
    private readonly record struct EditorSnapshot(string Text, int CaretLine, int CaretColumn, int SelectionStart, int VerticalScroll, int HorizontalScroll);
    private string[] _lines = [];
    private readonly NeonScrollBar _vbar = new(true) { Dock = DockStyle.Right };
    private readonly NeonScrollBar _hbar = new(false) { Dock = DockStyle.Bottom };
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private int _hoverLine = -1;
    private bool _hoverGutter;
    private int _lineH = 20;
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
    private Font _semi = Theme.CodeSemi, _bold = Theme.CodeBold, _italic = Theme.CodeItalic;
    private double _streakAt = -10, _hitAt = -10;
    private int _floorTick;
    private Dictionary<string, long>? _gp;
    private Dictionary<string, double>? _xmm;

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
    /// <summary>Linha executada no passo anterior (mostra os valores depois da execucao).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int PreviousLine { get; private set; } = -1;
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int MarkedLine { get; private set; } = -1;
    public bool IsDirty => _dirty;
    public string SourceText => string.Join(_newline, _lines) + (_endsWithNewline ? _newline : "");
    /// <summary>Linha do cursor (1-based).</summary>
    public int CaretLine => _caretLine + 1;

    private static readonly Regex Token = new(
        @"(?<com>;.*$)|(?<str>""[^""]*""|'[^']*'|`[^`]*`)|(?<num>\b(?:0x[0-9a-fA-F]+|[0-9][0-9a-fA-F]*h|\d+(?:\.\d+)?)\b)|(?<id>[%.$@?A-Za-z_][\w.$@?#~]*)|(?<other>.)",
        RegexOptions.Compiled);
    private static readonly Regex CToken = new(
        @"(?<com>//.*$)|(?<str>""(?:\\.|[^""\\])*""|'(?:\\.|[^'\\])*')|(?<num>\b\d[\w.]*\b)|(?<id>[#A-Za-z_]\w*)|(?<other>.)",
        RegexOptions.Compiled);
    private static readonly HashSet<string> CKeywords = [
        "int", "char", "void", "float", "double", "bool", "long", "short", "unsigned", "signed", "const", "static",
        "extern", "struct", "typedef", "enum", "union", "return", "if", "else", "for", "while", "do", "switch",
        "case", "break", "continue", "sizeof", "volatile", "inline", "size_t", "uint8_t", "uint32_t", "uint64_t", "int32_t", "NULL"];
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
        BackColor = Theme.Panel;
        Font = Theme.Code;
        Controls.Add(_vbar);
        Controls.Add(_hbar);
        _vbar.Scroll += (_, _) => Invalidate();
        _hbar.Scroll += (_, _) => Invalidate();
        Measure();
        Theme.OnTick(OnTick);
        Disposed += (_, _) => Theme.OffTick(OnTick);
        Theme.SettingsChanged += Invalidate;
        Disposed += (_, _) => Theme.SettingsChanged -= Invalidate;
    }

    protected override bool IsInputKey(Keys keyData)
    {
        return (keyData & Keys.KeyCode) is Keys.Left or Keys.Right or Keys.Up or Keys.Down or Keys.Home or Keys.End or Keys.Tab
            || base.IsInputKey(keyData);
    }

    // margem: bolinha de breakpoint | numero | marcador (achado / linha atual)
    private static int BpCol => Theme.S(22);
    private int NumCol => Math.Max(Theme.S(42), (int)(_charW * (_lines.Length.ToString(CultureInfo.InvariantCulture).Length + 1)) + Theme.S(10));
    private static int MarkCol => Theme.S(14);
    private int GutterWidth => BpCol + NumCol + MarkCol + Theme.S(4);
    private int TextBottom => ClientSize.Height - (_hbar.Visible ? _hbar.Height : 0);
    private int VisibleLines => Math.Max(1, TextBottom / _lineH);

    private void Measure()
    {
        using var g = CreateGraphics();
        var sz = TextRenderer.MeasureText(g, "MMMMMMMMMM", Font, Size.Empty, TextFormatFlags.NoPadding);
        _charW = sz.Width / 10f;
        _lineH = Math.Max((int)Math.Round(Font.Size * 20 / 13), Font.Height + 2);
    }

    protected override void OnFontChanged(EventArgs e)
    {
        base.OnFontChanged(e);
        if (!ReferenceEquals(Font, Theme.Code))
        {
            _semi = new Font(Theme.CodeSemi.FontFamily, Font.Size, Theme.CodeSemi.Style, GraphicsUnit.Pixel);
            _bold = new Font(Font.FontFamily, Font.Size, FontStyle.Bold, GraphicsUnit.Pixel);
            _italic = new Font(Font.FontFamily, Font.Size, FontStyle.Italic, GraphicsUnit.Pixel);
        }
        Measure();
        UpdateScroll();
    }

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
        if (line != CurrentLine)
        {
            PreviousLine = CurrentLine > 0 && line > 0 ? CurrentLine : -1;
            if (line > 0) _streakAt = Theme.Time;
        }
        CurrentLine = line;
        if (line <= 0) PreviousLine = -1;
        if (scroll && line > 0) ScrollTo(line);
        Invalidate();
    }

    /// <summary>Clarao vermelho na linha atual (parou num breakpoint).</summary>
    public void FlashHit() { _hitAt = Theme.Time; Invalidate(); }

    /// <summary>Valores atuais (registradores de 64 bits e xmm[0]) para os comentarios na linha atual/anterior.</summary>
    public void SetRegisterValues(Dictionary<string, long>? gp, Dictionary<string, double>? xmm)
    {
        _gp = gp;
        _xmm = xmm;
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
            _vbar.Value = Math.Clamp(line - 1 - VisibleLines / 3, 0, _vbar.MaxValue);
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

    private void OnTick()
    {
        if (!Visible || _lines.Length == 0) return;
        double now = Theme.Time;
        // a grade anda 1 px a cada ~0,1 s: 10 quadros/s bastam
        if (Theme.Decoration && ++_floorTick % 3 == 0) Invalidate(new Rectangle(GutterWidth, TextBottom - Theme.S(190), ClientSize.Width, Theme.S(190)));
        if (CurrentLine > 0 && (now - _streakAt < 0.6 || now - _hitAt < 0.7))
            Invalidate(new Rectangle(0, (CurrentLine - 1 - _vbar.Value) * _lineH, ClientSize.Width, _lineH));
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        if ((ModifierKeys & Keys.Control) != 0)
        {
            float size = Math.Clamp(Font.Size + (e.Delta > 0 ? Theme.Sf(1.3) : -Theme.Sf(1.3)), Theme.Sf(9), Theme.Sf(37));
            Font = new Font(Font.FontFamily, size, FontStyle.Regular, GraphicsUnit.Pixel);
            return;
        }
        _vbar.Value = _vbar.Value - Math.Sign(e.Delta) * 3;
        Invalidate();
    }

    private int LineAt(int y) => y / _lineH + _vbar.Value + 1;

    private int FlatCaret => _lines.Take(_caretLine).Sum(line => line.Length + 1) + _caretColumn;

    private (int Line, int Column) PositionAt(int x, int y)
    {
        int line = Math.Clamp(LineAt(y) - 1, 0, _lines.Length - 1);
        int col = (int)Math.Round((x - GutterWidth - Theme.S(4) + (int)(_hbar.Value * _charW)) / _charW);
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
        _vbar.Value = snapshot.VerticalScroll;
        _hbar.Value = snapshot.HorizontalScroll;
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
        bool gutter = e.X < GutterWidth;
        Cursor = gutter ? Cursors.Hand : Cursors.IBeam;
        int line = LineAt(e.Y);
        if (line == _hoverLine && gutter == _hoverGutter) return;
        _hoverLine = line;
        _hoverGutter = gutter;
        Invalidate(new Rectangle(0, 0, BpCol, ClientSize.Height));
        _tip.SetToolTip(this, Findings.TryGetValue(line, out var list) ? string.Join("\n", list.Select(f => f.Text)) : null);
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        _hoverLine = -1;
        Invalidate(new Rectangle(0, 0, BpCol, ClientSize.Height));
        base.OnMouseLeave(e);
    }

    protected override void OnMouseUp(MouseEventArgs e) { _dragSelecting = false; Capture = false; base.OnMouseUp(e); }

    protected override void OnMouseDoubleClick(MouseEventArgs e)
    {
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length || e.X < GutterWidth) return;
        int col = (int)((e.X - GutterWidth - Theme.S(4)) / _charW) + _hbar.Value;
        string text = _lines[line - 1].Replace("\t", "    ");
        if (col < 0 || col >= text.Length) return;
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
        int right = ClientSize.Width - _vbar.Width;
        if (Theme.Decoration) DrawFloor(g, gw, right);
        int first = _vbar.Value;
        int count = VisibleLines + 1;
        var flags = Theme.TextFlags;
        double now = Theme.Time;
        int numRight = BpCol + NumCol - Theme.S(10);
        int textY = (_lineH - Font.Height) / 2;
        var (selStart, selEnd) = Selection;
        for (int k = 0; k < count; k++)
        {
            int idx = first + k;
            if (idx >= _lines.Length) break;
            int line = idx + 1;
            int y = k * _lineH;
            if (y > e.ClipRectangle.Bottom) break;
            if (y + _lineH < e.ClipRectangle.Top) continue;
            var rowRect = new Rectangle(0, y, right, _lineH);
            if (line == CurrentLine) DrawCurrentRow(g, rowRect, now);
            else if (line == MarkedLine) { using var b = new SolidBrush(Theme.Sel); g.FillRectangle(b, rowRect); }
            if (line == CurrentLine && Theme.Motion && now - _hitAt < 0.6)
            {
                using var b = new SolidBrush(Theme.Alpha(Theme.Err, 0.18 * (1 - (now - _hitAt) / 0.6)));
                g.FillRectangle(b, rowRect);
            }
            // numero da linha
            string num = line.ToString(CultureInfo.InvariantCulture);
            int nw = TextRenderer.MeasureText(g, num, Font, Size.Empty, flags).Width;
            TextRenderer.DrawText(g, num, Font, new Point(numRight - nw, y + textY), line == CurrentLine ? Theme.Ink : Theme.Dim, flags);
            // margem de breakpoints: bolinha vermelha com brilho; pontinho = linha executavel
            g.SmoothingMode = SmoothingMode.AntiAlias;
            float d = Theme.Sf(9), cx = BpCol / 2f, cy = y + _lineH / 2f;
            if (Breakpoints.Contains(line))
            {
                for (int i = 3; i >= 1; i--)
                {
                    float kk = Theme.Sf(2.5 * i);
                    using var gb = new SolidBrush(Theme.Alpha(Theme.Err, 0.12));
                    g.FillEllipse(gb, cx - d / 2 - kk, cy - d / 2 - kk, d + 2 * kk, d + 2 * kk);
                }
                using var b = new SolidBrush(Theme.Err);
                g.FillEllipse(b, cx - d / 2, cy - d / 2, d, d);
            }
            else if (_hoverGutter && line == _hoverLine)
            {
                using var b = new SolidBrush(Theme.Alpha(Theme.Err, 0.4));
                g.FillEllipse(b, cx - d / 2, cy - d / 2, d, d);
            }
            else if (CodeLines.Contains(line))
            {
                using var b = new SolidBrush(Theme.Line);
                g.FillEllipse(b, cx - Theme.Sf(1.5), cy - Theme.Sf(1.5), Theme.Sf(3), Theme.Sf(3));
            }
            // marcador: achado (● erro / ▲ aviso) ou ▶ na linha atual
            int mx = BpCol + NumCol;
            Findings.TryGetValue(line, out var fl);
            Color sevColor = fl != null && fl.Any(f => f.Severity == "error") ? Theme.Err : Theme.Warn;
            if (line == CurrentLine)
            {
                using var b = new SolidBrush(Theme.Acc);
                float ax = mx + Theme.Sf(2), ah = Theme.Sf(5);
                g.FillPolygon(b, [new PointF(ax, cy - ah), new PointF(ax + Theme.Sf(8), cy), new PointF(ax, cy + ah)]);
            }
            else if (fl != null)
            {
                using var b = new SolidBrush(sevColor);
                float s = Theme.Sf(4.5);
                if (sevColor == Theme.Err) g.FillEllipse(b, mx + Theme.Sf(2), cy - s, 2 * s, 2 * s);
                else g.FillPolygon(b, [new PointF(mx + Theme.Sf(2), cy + s), new PointF(mx + Theme.Sf(2) + 2 * s, cy + s), new PointF(mx + Theme.Sf(2) + s, cy - s)]);
            }
            g.SmoothingMode = SmoothingMode.None;
            int codeX = gw + Theme.S(4) - (int)(_hbar.Value * _charW);
            int lo = 0, hi = 0;
            if (selEnd > selStart)
            {
                int flatStart = _lines.Take(idx).Sum(s => s.Length + 1);
                lo = Math.Max(selStart, flatStart) - flatStart;
                hi = Math.Min(selEnd, flatStart + _lines[idx].Length) - flatStart;
            }
            var oldClip = g.Clip;
            g.SetClip(new Rectangle(gw, y, right - gw, _lineH));
            if (hi > lo)
            {
                using var selectionBrush = new SolidBrush(Theme.Alpha(Theme.Acc2, 0.28));
                g.FillRectangle(selectionBrush, codeX + (int)(lo * _charW), y + 1, (int)Math.Ceiling((hi - lo) * _charW), _lineH - 2);
            }
            string shown = _lines[idx].Replace("\t", "    ");
            DrawCode(g, shown, codeX, y + textY, flags);
            if (fl != null)
            {
                using var pen = new Pen(Theme.Alpha(sevColor, 0.85));
                int ux0 = codeX + (int)(Math.Max(0, shown.Length - shown.TrimStart().Length) * _charW);
                int ux1 = Math.Max(ux0 + Theme.S(20), codeX + (int)(shown.TrimEnd().Length * _charW));
                for (int x = ux0; x < ux1; x += Theme.S(4))
                    g.DrawLine(pen, x, y + _lineH - Theme.S(3), x + Theme.S(2), y + _lineH - Theme.S(1));
            }
            if ((line == CurrentLine || line == PreviousLine) && _gp != null)
            {
                string iv = InlineValues(shown);
                if (iv.Length > 0)
                    TextRenderer.DrawText(g, iv, _italic, new Point(codeX + (int)(shown.TrimEnd().Length * _charW) + Theme.S(18), y + textY), Theme.Mut, flags);
            }
            if (Focused && idx == _caretLine)
            {
                int cx2 = codeX + (int)Math.Round(_caretColumn * _charW);
                using var caretPen = new Pen(Theme.Ink);
                g.DrawLine(caretPen, cx2, y + Theme.S(3), cx2, y + _lineH - Theme.S(3));
            }
            g.Clip = oldClip;
            oldClip.Dispose();
        }
        using (var pen = new Pen(Theme.Alpha(Theme.Line, 0.6))) g.DrawLine(pen, gw - 1, 0, gw - 1, ClientSize.Height);
        if (_vbar.Visible && _hbar.Visible)
        {
            using var b = new SolidBrush(BackColor);
            g.FillRectangle(b, right, TextBottom, _vbar.Width, _hbar.Height);
        }
    }

    /// <summary>Linha atual em gradiente magenta→ciano, com filetes e o rastro de luz a cada passo.</summary>
    private void DrawCurrentRow(Graphics g, Rectangle r, double now)
    {
        using (var lg = new LinearGradientBrush(r, Color.Transparent, Color.Transparent, 0f))
        {
            lg.InterpolationColors = new ColorBlend
            {
                Colors = [Theme.Alpha(Theme.Acc, 0.28), Theme.Alpha(Theme.Acc2, 0.08), Color.FromArgb(0, Theme.Acc2)],
                Positions = [0f, 0.7f, 1f],
            };
            g.FillRectangle(lg, r);
        }
        using (var pen = new Pen(Theme.Alpha(Theme.Acc, 0.5)))
        {
            g.DrawLine(pen, r.X, r.Y, r.Right, r.Y);
            g.DrawLine(pen, r.X, r.Bottom - 1, r.Right, r.Bottom - 1);
        }
        double t = (now - _streakAt) / 0.55;
        if (!Theme.Decoration || !Theme.Motion || t < 0 || t >= 1) return;
        float w = Theme.Sf(160);
        float x = (float)(-w + Theme.EaseOut(t) * (Theme.Sf(900) + w));
        var br = new RectangleF(r.X + x, r.Y, w, r.Height);
        using var sb = new LinearGradientBrush(br, Color.Transparent, Color.Transparent, 0f)
        {
            InterpolationColors = new ColorBlend
            {
                Colors = [Color.Transparent, Color.FromArgb((int)(56 * (1 - t)), 255, 255, 255), Color.Transparent],
                Positions = [0f, 0.5f, 1f],
            },
        };
        g.FillRectangle(sb, br);
    }

    /// <summary>Grade em perspectiva (.grid-floor): plano girado 62° com perspectiva 260 px, linhas a cada
    /// 60 x 30 px andando na direcao de quem olha, desvanecendo para o horizonte.</summary>
    private void DrawFloor(Graphics g, int left, int right)
    {
        int bottom = TextBottom;
        float H = Theme.Sf(190), P = Theme.Sf(260);
        float W = right - left;
        if (W <= 0 || bottom < H) return;
        double sin = Math.Sin(62 * Math.PI / 180), cos = Math.Cos(62 * Math.PI / 180);
        float cx = left + W / 2f;
        double phase = Theme.Motion ? Theme.Time % 3 / 3 : 0;
        (float Y, float S) Project(double v)
        {
            double s = P / (P + v * sin);
            double above = (v * cos - H / 2) * s + H / 2;
            return ((float)(bottom - above), (float)s);
        }
        static double Mask(double v, double h) => Math.Clamp((h - v) / (h * 0.7), 0, 1);
        const double opacity = 0.55 * 0.30;
        var old = g.SmoothingMode;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        float half = W * 0.7f;
        // linhas horizontais
        float step = Theme.Sf(30);
        for (double v = (1 - phase) * step - step; v < H; v += step)
        {
            if (v < 0) continue;
            var (y, s) = Project(v);
            using var pen = new Pen(Theme.Alpha(Theme.Acc, opacity * Mask(v, H)), 1f);
            g.DrawLine(pen, cx - half * s, y, cx + half * s, y);
        }
        // linhas verticais (convergindo), em trechos para o desvanecimento
        float colStep = Theme.Sf(60);
        for (float xp = -half; xp <= half; xp += colStep)
        {
            const int seg = 8;
            for (int i = 0; i < seg; i++)
            {
                double v0 = H * i / seg, v1 = H * (i + 1) / seg;
                var (y0, s0) = Project(v0);
                var (y1, s1) = Project(v1);
                using var pen = new Pen(Theme.Alpha(Theme.Acc, opacity * Mask((v0 + v1) / 2, H)), 1f);
                g.DrawLine(pen, cx + xp * s0, y0, cx + xp * s1, y1);
            }
        }
        g.SmoothingMode = old;
    }

    private void DrawCode(Graphics g, string text, int x, int y, TextFormatFlags flags)
    {
        var rx = _isAsm ? Token : CToken;
        bool firstId = true;
        foreach (Match m in rx.Matches(text))
        {
            Color c = Theme.Ink;
            Font f = Font;
            if (m.Groups["com"].Success) { c = Theme.Dim; f = _italic; }
            else if (m.Groups["str"].Success) c = Theme.Str;
            else if (m.Groups["num"].Success) c = Theme.Num;
            else if (m.Groups["id"].Success)
            {
                string w = m.Value;
                if (_isAsm)
                {
                    bool isLabelDef = firstId && text[(m.Index + m.Length)..].TrimStart().StartsWith(':');
                    if (w.StartsWith('%')) c = Theme.Lab;
                    else if (Directives.Contains(w.ToLowerInvariant())) c = firstId ? Theme.Lab : Theme.Mut;
                    else if (Registers.Contains(w)) c = Theme.Acc;
                    else if (isLabelDef) { c = Theme.Lab; f = _bold; }
                    else if (firstId) { c = Theme.Acc2; f = _semi; }
                    else if (w.StartsWith('.')) c = Theme.Lab;
                    firstId = false;
                }
                else if (w.StartsWith('#')) c = Theme.Lab;
                else if (CKeywords.Contains(w)) { c = Theme.Acc2; f = _semi; }
            }
            else if (m.Value is "[" or "]") c = Theme.Mut;
            if (m.Value.Trim().Length == 0) continue;
            TextRenderer.DrawText(g, m.Value, f, new Point(x + (int)Math.Round(_charW * m.Index), y), c, flags);
        }
    }

    private static readonly Regex RegToken = new(@"\b(r[a-d]x|r[sd]i|r[sb]p|rip|r\d{1,2}[dwb]?|e[a-d]x|e[sd]i|e[sb]p|[a-d][xlh]|[sd]il|[sb]pl|[sd]i|[sb]p|xmm\d{1,2})\b",
        RegexOptions.Compiled | RegexOptions.IgnoreCase);

    /// <summary>"rcx = 0x3a   xmm0 = 412.5" para os registradores citados na linha (comentarios fora).</summary>
    private string InlineValues(string line)
    {
        int sc = line.IndexOf(';');
        string code = sc >= 0 ? line[..sc] : line;
        var parts = new List<string>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (Match m in RegToken.Matches(code))
        {
            string name = m.Value.ToLowerInvariant();
            if (!seen.Add(name)) continue;
            string? v = RegisterText(name);
            if (v != null) parts.Add($"{name} = {v}");
            if (parts.Count == 3) break;
        }
        return string.Join("   ", parts);
    }

    private string? RegisterText(string name)
    {
        if (name.StartsWith("xmm", StringComparison.Ordinal))
            return _xmm != null && _xmm.TryGetValue(name, out double f) ? f.ToString("G7", CultureInfo.InvariantCulture) : null;
        var info = RegInfo(name);
        if (info == null || _gp == null || !_gp.TryGetValue(info.Value.Family, out long v)) return null;
        ulong u = (ulong)v;
        if (info.Value.High) u = (u >> 8) & 0xff;
        else if (info.Value.Bits < 64) u &= (1UL << info.Value.Bits) - 1;
        return u < 10 ? u.ToString(CultureInfo.InvariantCulture) : "0x" + u.ToString("x", CultureInfo.InvariantCulture);
    }

    private static (string Family, int Bits, bool High)? RegInfo(string r)
    {
        foreach (var b in new[] { "a", "b", "c", "d" })
        {
            if (r == $"r{b}x") return ($"r{b}x", 64, false);
            if (r == $"e{b}x") return ($"r{b}x", 32, false);
            if (r == $"{b}x") return ($"r{b}x", 16, false);
            if (r == $"{b}l") return ($"r{b}x", 8, false);
            if (r == $"{b}h") return ($"r{b}x", 8, true);
        }
        foreach (var b in new[] { "si", "di", "sp", "bp" })
        {
            if (r == $"r{b}") return ($"r{b}", 64, false);
            if (r == $"e{b}") return ($"r{b}", 32, false);
            if (r == b) return ($"r{b}", 16, false);
            if (r == $"{b}l") return ($"r{b}", 8, false);
        }
        if (r == "rip") return ("rip", 64, false);
        var m = Regex.Match(r, @"^r(\d{1,2})([dwb]?)$");
        if (m.Success)
        {
            string fam = "r" + m.Groups[1].Value;
            return m.Groups[2].Value switch { "d" => (fam, 32, false), "w" => (fam, 16, false), "b" => (fam, 8, false), _ => (fam, 64, false) };
        }
        return null;
    }
}
