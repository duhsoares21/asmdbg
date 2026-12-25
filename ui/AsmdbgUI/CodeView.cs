using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.Text;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Troca de um trecho (linhas e colunas a partir de 0).</summary>
public readonly record struct TextEdit(int StartLine, int StartCol, int EndLine, int EndCol, string Text);

/// <summary>Visualizador/editor de codigo (asm/C): numeros de linha, margem de breakpoints, linha atual com
/// rastro de luz, marcadores de achados, valores de registradores na linha e grade synthwave ao fundo.
/// Edicao basica: selecao por teclado e mouse, indentar/desindentar, operacoes de linha, comentar,
/// desfazer/refazer e busca/substituicao no arquivo.</summary>
public sealed partial class CodeView : Control
{
    private readonly record struct EditorSnapshot(string Text, int CaretLine, int CaretColumn, int SelectionStart, int VerticalScroll, int HorizontalScroll);
    public const int TabSize = 4;
    private const int UndoLimit = 400;
    private string[] _lines = [""];
    private readonly NeonScrollBar _vbar = new(true) { Dock = DockStyle.Right };
    private readonly NeonScrollBar _hbar = new(false) { Dock = DockStyle.Bottom };
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private int _hoverLine = -1;
    private bool _hoverGutter;
    private int _lineH = 20;
    private float _charW = 8;
    private bool _isAsm => ReferenceEquals(Language, Language.Asm);
    private int _indentSize = TabSize;
    private bool _useTabs;
    private int _caretLine;
    private int _caretColumn;
    private int _desiredVCol = -1;
    private int _selectionStart = -1;
    private bool _dragSelecting;
    private bool _dirty;
    private string _newline = "\n";
    private bool _endsWithNewline;
    private Stack<EditorSnapshot> _undo = new();
    private readonly Stack<EditorSnapshot> _redo = new();
    private Font _semi = Theme.CodeSemi, _bold = Theme.CodeBold, _italic = Theme.CodeItalic;
    private double _streakAt = -10, _hitAt = -10;
    private int _floorTick;
    private Dictionary<string, long>? _gp;
    private Dictionary<string, double>? _xmm;
    private string? _search;
    private bool _searchCase;

    public event Action<int>? BreakpointToggled;
    public event Action<string>? WordActivated;
    public event Action? ContentChanged;
    /// <summary>Cursor ou selecao mudou (atualiza a barra de busca e o cabecalho).</summary>
    public event Action? CaretMoved;
    /// <summary>O texto foi trocado por fora da edicao (recarregado do disco) ou o arquivo mudou de nome.</summary>
    public event Action? TextReplaced;
    /// <summary>Posicao do texto debaixo do mouse (a partir de 0), quando muda; null = fora do texto.</summary>
    public event Action<(int Line, int Col)?>? PointerMoved;
    private (int Line, int Col)? _pointer;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string FilePath { get; private set; } = "";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public HashSet<int> Breakpoints { get; } = [];
    /// <summary>Linguagem do arquivo (cor, comentario, recolhimento), pelo nome dele.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Language Language { get; private set; } = Language.Asm;
    /// <summary>Codificacao em que o arquivo foi lido e volta a ser gravado.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Encoding FileEncoding { get; set; } = TextFile.Utf8;
    /// <summary>Modo Editor: sem breakpoints, e arquivo de tipo desconhecido e texto (num projeto, e asm).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool EditorOnly { get; init; }
    public bool UsesCrlf => _newline == "\r\n";
    /// <summary>Linha do marcador de frame do TimeFlow neste arquivo (⧗ na margem); 0 = nenhuma.</summary>
    [System.ComponentModel.Browsable(false), System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
    public int FrameMarkerLine { get; set; }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public HashSet<int> CodeLines { get; private set; } = [];
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Dictionary<int, List<(string Severity, string Text)>> Findings { get; } = [];
    /// <summary>Erros/avisos do ultimo build (E2): marca na margem e sublinhado ondulado na linha.</summary>
    public Dictionary<int, List<(string Severity, string Text)>> BuildErrors { get; } = [];
    private Dictionary<int, List<LspDiagnostic>> _diagnostics = [];
    /// <summary>Erros do language server: marca na margem e sublinhado so no trecho.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public IReadOnlyList<LspDiagnostic> Diagnostics
    {
        get => [.. _diagnostics.Values.SelectMany(d => d)];
        set { _diagnostics = value.GroupBy(d => d.Line + 1).ToDictionary(g => g.Key, g => g.ToList()); Invalidate(); }
    }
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
    /// <summary>Coluna do cursor (0 = inicio) e texto da linha do cursor (E5: autocompletar).</summary>
    public int CaretColumn => _caretColumn;
    public string CaretLineText => _lines.Length == 0 ? "" : _lines[_caretLine];
    /// <summary>Canto inferior esquerdo do cursor, em coordenadas do controle.</summary>
    public Point CaretPoint => PointOf(_caretLine, _caretColumn);
    /// <summary>Canto inferior esquerdo de uma posicao do texto (a partir de 0).</summary>
    public Point PointOf(int line, int col)
    {
        line = Math.Clamp(line, 0, _lines.Length - 1);
        return new(TextLeft + (int)((VisualCol(_lines[line], col) - _hbar.Value) * _charW), (Row(line) - _vbar.Value + 1) * _lineH);
    }
    public int LineHeight => _lineH;
    /// <summary>Teclas antes do editor (lista de autocompletar aberta): true = consumida.</summary>
    [System.ComponentModel.Browsable(false), System.ComponentModel.DesignerSerializationVisibility(System.ComponentModel.DesignerSerializationVisibility.Hidden)]
    public Func<Keys, bool>? KeyInterceptor { get; set; }
    /// <summary>Caractere digitado (depois de inserido).</summary>
    public event Action<char>? CharTyped;

    /// <summary>Troca os 'count' caracteres antes do cursor por 'text' (aceitar um item do autocompletar).</summary>
    public void ReplaceBeforeCaret(int count, string text)
    {
        _selectionStart = FlatCaret - Math.Clamp(count, 0, _caretColumn);
        ReplaceSelection(text);
    }
    public int LineCount => _lines.Length;

    private static readonly Regex Token = new(
        @"(?<com>;.*$)|(?<str>""[^""]*""|'[^']*'|`[^`]*`)|(?<num>\b(?:0x[0-9a-fA-F]+|[0-9][0-9a-fA-F]*h|\d+(?:\.\d+)?)\b)|(?<id>[%.$@?A-Za-z_][\w.$@?#~]*)|(?<other>.)",
        RegexOptions.Compiled);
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
            or Keys.PageUp or Keys.PageDown or Keys.Escape || base.IsInputKey(keyData);
    }

    // ───────────────────────── colunas visuais (tab = proxima parada de 4) ─────────────────────────
    public static string ExpandTabs(string s)
    {
        if (!s.Contains('\t')) return s;
        var sb = new StringBuilder(s.Length + 8);
        foreach (char ch in s)
        {
            if (ch == '\t') sb.Append(' ', TabSize - sb.Length % TabSize);
            else sb.Append(ch);
        }
        return sb.ToString();
    }

    public static int VisualCol(string s, int col)
    {
        int v = 0;
        for (int i = 0; i < col && i < s.Length; i++) v = s[i] == '\t' ? (v / TabSize + 1) * TabSize : v + 1;
        return v;
    }

    private static int RawCol(string s, double vcol)
    {
        int v = 0;
        for (int i = 0; i < s.Length; i++)
        {
            int nv = s[i] == '\t' ? (v / TabSize + 1) * TabSize : v + 1;
            if (vcol < (v + nv) / 2.0) return i;
            v = nv;
        }
        return s.Length;
    }

    // margem: bolinha de breakpoint | numero | marcador (achado / linha atual)
    private static int BpCol => Theme.S(22);
    private int NumCol => Math.Max(Theme.S(42), (int)(_charW * (_lines.Length.ToString(CultureInfo.InvariantCulture).Length + 1)) + Theme.S(10));
    private static int MarkCol => Theme.S(14);
    private int GutterWidth => BpCol + NumCol + MarkCol + Theme.S(4);
    private int TextLeft => GutterWidth + Theme.S(4);
    private int TextBottom => ClientSize.Height - (_hbar.Visible ? _hbar.Height : 0);
    private int VisibleLines => Math.Max(1, TextBottom / _lineH);
    private int VisibleCols => Math.Max(1, (int)((ClientSize.Width - TextLeft - _vbar.Width) / _charW));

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
        Language = LanguageOf(path);
        _newline = text.Contains("\r\n", StringComparison.Ordinal) ? "\r\n" : "\n";
        SetContent(text.Replace("\r\n", "\n"));
        DetectIndent();
        _caretLine = _caretColumn = 0;
        _selectionStart = -1;
        _dirty = false;
        _undo.Clear();
        _redo.Clear();
        CodeLines = [.. codeLines];
        UpdateScroll();
        Invalidate();
        TextReplaced?.Invoke();
    }

    private Language LanguageOf(string path) => Language.ForPath(path) ?? (EditorOnly ? Language.Plain : Language.Asm);

    /// <summary>Tab ou espacos conforme o arquivo; fora do asm e do C, tambem quantos espacos (muito JS e YAML usa 2).</summary>
    private void DetectIndent()
    {
        int tabs = _lines.Count(l => l.StartsWith('\t')), spaces = _lines.Count(l => l.StartsWith("  ", StringComparison.Ordinal));
        _useTabs = tabs > spaces || tabs + spaces == 0 && Language.Name is "Makefile" or "Go";
        _indentSize = TabSize;
        if (_isAsm || Language == Language.C) return;
        var steps = new Dictionary<int, int>();
        int previous = 0;
        foreach (string l in _lines)
        {
            int n = 0;
            while (n < l.Length && l[n] == ' ') n++;
            if (n == l.Length || l[n] == '\t') continue;
            if (n - previous is 2 or 3 or 4 or 8) steps[n - previous] = steps.GetValueOrDefault(n - previous) + 1;
            previous = n;
        }
        if (steps.Count > 0) _indentSize = steps.MaxBy(s => s.Value).Key;
    }

    /// <summary>Texto normalizado (\n) para as linhas; a quebra final fica implicita, como no SetText.</summary>
    private void SetContent(string content)
    {
        _endsWithNewline = content.EndsWith('\n');
        _lines = content.Split('\n');
        if (_endsWithNewline && _lines.Length > 1) _lines = _lines[..^1];
        if (_lines.Length == 0) _lines = [""];
        RecomputeFolds();
    }

    private string Content => string.Join("\n", _lines) + (_endsWithNewline ? "\n" : "");

    public void MarkSaved() => _dirty = false;

    /// <summary>Arquivo renomeado/movido no disco: o editor passa a gravar no caminho novo (texto e alteracoes ficam).</summary>
    public void Rename(string path)
    {
        FilePath = path;
        Language = LanguageOf(path);
        RecomputeFolds();
        UpdateScroll();
        Invalidate();
        TextReplaced?.Invoke();
    }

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

    /// <summary>Rola para a linha (1-based), deixando-a no terco de cima se estiver fora da tela.</summary>
    public void ScrollTo(int line)
    {
        RevealLine(line - 1);
        int top = _vbar.Value, row = Row(line - 1);
        if (row < top || row >= top + VisibleLines - 1)
            _vbar.Value = Math.Clamp(row - VisibleLines / 3, 0, _vbar.MaxValue);
        Invalidate();
    }

    /// <summary>Rolagem minima para o cursor ficar visivel (vertical e horizontal).</summary>
    private void EnsureCaretVisible()
    {
        RevealLine(_caretLine);
        int top = _vbar.Value, vis = VisibleLines, row = Row(_caretLine);
        if (row < top) _vbar.Value = row;
        else if (row > top + vis - 1) _vbar.Value = row - vis + 1;
        int vc = VisualCol(_lines[_caretLine], _caretColumn), cols = VisibleCols;
        if (vc < _hbar.Value) _hbar.Value = Math.Max(0, vc - 4);
        else if (vc > _hbar.Value + cols - 2) _hbar.Value = vc - cols + 4;
    }

    private void UpdateScroll()
    {
        _vbar.Minimum = 0;
        _vbar.LargeChange = Math.Max(1, VisibleLines);
        _vbar.Maximum = Math.Max(0, VisibleRowCount + _vbar.LargeChange - 2);
        int longest = _lines.Length == 0 ? 0 : _lines.Max(l => ExpandTabs(l).Length);
        int visCols = VisibleCols;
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
            Invalidate(new Rectangle(0, (Row(CurrentLine - 1) - _vbar.Value) * _lineH, ClientSize.Width, _lineH));
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        if ((ModifierKeys & Keys.Control) != 0)
        {
            float size = Math.Clamp(Font.Size + (e.Delta > 0 ? Theme.Sf(1.3) : -Theme.Sf(1.3)), Theme.Sf(9), Theme.Sf(37));
            Font = new Font(Font.FontFamily, size, FontStyle.Regular, GraphicsUnit.Pixel);
            return;
        }
        if ((ModifierKeys & Keys.Shift) != 0) _hbar.Value -= Math.Sign(e.Delta) * 6;
        else _vbar.Value -= Math.Sign(e.Delta) * 3;
        SetPointer(null);
        Invalidate();
    }

    private void SetPointer((int Line, int Col)? at)
    {
        if (at == _pointer) return;
        _pointer = at;
        PointerMoved?.Invoke(at);
    }

    /// <summary>Caractere debaixo do ponto, ou null (margem, depois do fim da linha ou do arquivo).</summary>
    private (int Line, int Col)? CharAt(int x, int y)
    {
        int line = LineAt(y) - 1;
        if (x < TextLeft || y >= TextBottom || line < 0 || line >= _lines.Length) return null;
        int v = (int)Math.Floor((x - TextLeft) / (double)_charW) + _hbar.Value, col = 0;
        while (col < _lines[line].Length && VisualCol(_lines[line], col + 1) <= v) col++;
        return col < _lines[line].Length ? (line, col) : null;
    }

    // ───────────────────────── posicoes e selecao ─────────────────────────
    private int LineAt(int y) => LineOfRow((int)Math.Floor((double)y / _lineH) + _vbar.Value) + 1;

    private int Flat(int line, int col)
    {
        int f = 0;
        for (int i = 0; i < line; i++) f += _lines[i].Length + 1;
        return f + col;
    }

    private (int Line, int Col) Pos(int flat)
    {
        int l = 0;
        while (l < _lines.Length - 1 && flat > _lines[l].Length) { flat -= _lines[l].Length + 1; l++; }
        return (l, Math.Clamp(flat, 0, _lines[l].Length));
    }

    private int FlatCaret => Flat(_caretLine, _caretColumn);

    private (int Line, int Column) PositionAt(int x, int y)
    {
        int line = Math.Clamp(LineAt(y) - 1, 0, _lines.Length - 1);
        double vcol = (x - TextLeft) / (double)_charW + _hbar.Value;
        return (line, RawCol(_lines[line], vcol));
    }

    private (int Start, int End) Selection
    {
        get
        {
            int caret = FlatCaret;
            return _selectionStart < 0 ? (caret, caret) : (Math.Min(caret, _selectionStart), Math.Max(caret, _selectionStart));
        }
    }

    public bool HasSelection => _selectionStart >= 0 && _selectionStart != FlatCaret;

    public string SelectedText
    {
        get
        {
            var (a, b) = Selection;
            return b > a ? Content[a..b] : "";
        }
    }

    /// <summary>Linhas (0-based) cobertas pela selecao; uma selecao que termina na coluna 0 nao inclui essa linha.</summary>
    private (int First, int Last) SelectedLines()
    {
        if (!HasSelection) return (_caretLine, _caretLine);
        var (a, b) = Selection;
        var pa = Pos(a);
        var pb = Pos(b);
        int last = pb.Col == 0 && pb.Line > pa.Line ? pb.Line - 1 : pb.Line;
        return (pa.Line, last);
    }

    private void MoveCaret(int line, int col, bool extend, bool keepDesired = false)
    {
        if (extend) { if (_selectionStart < 0) _selectionStart = FlatCaret; }
        else _selectionStart = -1;
        _caretLine = Math.Clamp(line, 0, _lines.Length - 1);
        _caretColumn = Math.Clamp(col, 0, _lines[_caretLine].Length);
        if (!keepDesired) _desiredVCol = VisualCol(_lines[_caretLine], _caretColumn);
        if (_selectionStart == FlatCaret) _selectionStart = -1;
        EnsureCaretVisible();
        Invalidate();
        CaretMoved?.Invoke();
    }

    /// <summary>Seleciona (linha 1-based, coluna 0-based, tamanho) e rola ate la.</summary>
    public void Select(int line, int col, int length)
    {
        int l = Math.Clamp(line - 1, 0, _lines.Length - 1);
        int c = Math.Clamp(col, 0, _lines[l].Length);
        _selectionStart = -1;
        _caretLine = l;
        _caretColumn = c;
        if (length > 0)
        {
            _selectionStart = FlatCaret;
            var end = Pos(_selectionStart + length);
            _caretLine = end.Line;
            _caretColumn = end.Col;
        }
        _desiredVCol = VisualCol(_lines[_caretLine], _caretColumn);
        ScrollTo(_caretLine + 1);
        EnsureCaretVisible();
        Invalidate();
        CaretMoved?.Invoke();
    }

    public void GoToLine(int line) => Select(line, 0, 0);

    /// <summary>Arquivo NASM (.asm/.inc/...) e nao C.</summary>
    public bool IsAsm => _isAsm;

    /// <summary>Palavra no cursor para o F1; inclui o '%' (NASM) ou o '#' (C, com espacos entre o '#' e
    /// a diretiva) do pre-processador. Null se o cursor nao estiver numa palavra.</summary>
    public string? WordAtCaret()
    {
        if (_lines.Length == 0) return null;
        string text = _lines[_caretLine];
        int col = Math.Clamp(_caretColumn, 0, text.Length);
        int a = col, b = col;
        // in C a name has no '.', '@', '$' or '?': "ball.x" is two names (the asm keeps local labels whole)
        Func<char, bool> isWord = _isAsm ? IsWordChar : c => char.IsLetterOrDigit(c) || c == '_';
        while (a > 0 && isWord(text[a - 1])) a--;
        while (b < text.Length && isWord(text[b])) b++;
        if (a == b) return null;
        if (a > 0 && text[a - 1] == '%') a--;
        else if (!_isAsm)
        {
            int h = a;
            while (h > 0 && text[h - 1] is ' ' or '\t') h--;
            if (h > 0 && text[h - 1] == '#' && text[..(h - 1)].Trim().Length == 0) return "#" + text[a..b];
        }
        return text[a..b];
    }

    /// <summary>No asm e no C de um projeto, `.loop` e `p.x` sao uma palavra so (vao assim para a aba Memoria).</summary>
    private bool IsWordChar(char c) => char.IsLetterOrDigit(c) || c == '_' || c is '.' or '@' or '$' or '?' && (_isAsm || !EditorOnly && Language == Language.C);

    private (int Line, int Col) WordLeft(int line, int col)
    {
        if (col == 0) return line > 0 ? (line - 1, _lines[line - 1].Length) : (0, 0);
        string s = _lines[line];
        int i = col;
        while (i > 0 && char.IsWhiteSpace(s[i - 1])) i--;
        if (i > 0 && IsWordChar(s[i - 1])) while (i > 0 && IsWordChar(s[i - 1])) i--;
        else if (i > 0) while (i > 0 && !IsWordChar(s[i - 1]) && !char.IsWhiteSpace(s[i - 1])) i--;
        return (line, i);
    }

    private (int Line, int Col) WordRight(int line, int col)
    {
        string s = _lines[line];
        if (col >= s.Length) return line < _lines.Length - 1 ? (line + 1, 0) : (line, s.Length);
        int i = col;
        if (IsWordChar(s[i])) while (i < s.Length && IsWordChar(s[i])) i++;
        else if (!char.IsWhiteSpace(s[i])) while (i < s.Length && !IsWordChar(s[i]) && !char.IsWhiteSpace(s[i])) i++;
        while (i < s.Length && char.IsWhiteSpace(s[i])) i++;
        return (line, i);
    }

    // ───────────────────────── edicao ─────────────────────────
    private void BeginEdit()
    {
        _undo.Push(CaptureSnapshot());
        if (_undo.Count > UndoLimit) _undo = new Stack<EditorSnapshot>(_undo.Take(UndoLimit / 2).Reverse());
        _redo.Clear();
    }

    private void EndEdit()
    {
        _dirty = true;
        UpdateScroll();
        _desiredVCol = VisualCol(_lines[_caretLine], _caretColumn);
        EnsureCaretVisible();
        ContentChanged?.Invoke();
        CaretMoved?.Invoke();
        Invalidate();
    }

    private void ReplaceSelection(string value)
    {
        var (start, end) = Selection;
        string content = Content;
        BeginEdit();
        value = value.Replace("\r\n", "\n");
        content = content[..start] + value + content[end..];
        SetContent(content);
        (_caretLine, _caretColumn) = Pos(start + value.Length);
        _selectionStart = -1;
        EndEdit();
    }

    /// <summary>Aplica varias trocas de uma vez (um desfazer so). O cursor fica depois do texto da edicao `main`
    /// (ou `caretInside` caracteres depois do comeco dele), ou acompanha o texto em que estava. Trocas que se sobrepoem nao sao aplicadas.</summary>
    public bool ApplyEdits(IReadOnlyList<TextEdit> edits, int main = -1, int? caretInside = null)
    {
        string content = Content;
        int Offset(int line, int col) => line >= _lines.Length ? content.Length : Flat(Math.Max(0, line), Math.Clamp(col, 0, _lines[Math.Max(0, line)].Length));
        var spans = edits.Select((e, i) => (Start: Offset(e.StartLine, e.StartCol), End: Offset(e.EndLine, e.EndCol), Text: e.Text.Replace("\r\n", "\n"), Index: i))
            .OrderBy(s => s.Start).ThenBy(s => s.End).ToList();
        for (int i = 0; i < spans.Count; i++)
            if (spans[i].End < spans[i].Start || i > 0 && spans[i].Start < spans[i - 1].End) return false;
        if (spans.Count == 0) return true;
        int caret = FlatCaret, delta = 0, target = -1, last = 0;
        var result = new StringBuilder();
        foreach (var s in spans)
        {
            result.Append(content, last, s.Start - last).Append(s.Text);
            last = s.End;
            if (main < 0 && s.End <= caret) target = caret + delta + s.Text.Length - (s.End - s.Start);
            delta += s.Text.Length - (s.End - s.Start);
            if (s.Index == main) target = result.Length - s.Text.Length + Math.Clamp(caretInside ?? s.Text.Length, 0, s.Text.Length);
        }
        result.Append(content, last, content.Length - last);
        BeginEdit();
        SetContent(result.ToString());
        (_caretLine, _caretColumn) = Pos(Math.Clamp(target < 0 ? caret : target, 0, result.Length));
        _selectionStart = -1;
        EndEdit();
        return true;
    }

    /// <summary>Palavra em volta de uma posicao (a partir de 0); fora de uma palavra, so o caractere.</summary>
    public (int Line, int Col, int EndLine, int EndCol) WordRange(int line, int col)
    {
        string s = _lines[Math.Clamp(line, 0, _lines.Length - 1)];
        int a = Math.Clamp(col, 0, s.Length), b = a;
        while (a > 0 && (char.IsLetterOrDigit(s[a - 1]) || s[a - 1] == '_')) a--;
        while (b < s.Length && (char.IsLetterOrDigit(s[b]) || s[b] == '_')) b++;
        return (line, a, line, Math.Max(b, col + 1));
    }

    /// <summary>Troca as linhas first..last (0-based) por outras e reposiciona cursor e ancora.</summary>
    private void ReplaceLines(int first, int last, IEnumerable<string> replacement, (int Line, int Col) caret, (int Line, int Col)? anchor)
    {
        BeginEdit();
        var list = _lines.ToList();
        list.RemoveRange(first, last - first + 1);
        list.InsertRange(first, replacement);
        if (list.Count == 0) list.Add("");
        _lines = [.. list];
        RecomputeFolds();
        _caretLine = Math.Clamp(caret.Line, 0, _lines.Length - 1);
        _caretColumn = Math.Clamp(caret.Col, 0, _lines[_caretLine].Length);
        if (anchor is { } an)
        {
            int al = Math.Clamp(an.Line, 0, _lines.Length - 1);
            _selectionStart = Flat(al, Math.Clamp(an.Col, 0, _lines[al].Length));
            if (_selectionStart == FlatCaret) _selectionStart = -1;
        }
        else _selectionStart = -1;
        EndEdit();
    }

    private (int Line, int Col)? AnchorPos => _selectionStart >= 0 ? Pos(_selectionStart) : null;

    private string IndentUnit(int vcol) => _useTabs ? "\t" : new string(' ', _indentSize - vcol % _indentSize);

    private void IndentLines(int first, int last)
    {
        string unit = _useTabs ? "\t" : new string(' ', _indentSize);
        var added = new int[_lines.Length];
        var repl = new List<string>();
        for (int i = first; i <= last; i++)
        {
            if (_lines[i].Length == 0) { repl.Add(""); continue; }
            repl.Add(unit + _lines[i]);
            added[i] = unit.Length;
        }
        (int, int) Shift((int Line, int Col) p) => (p.Line, p.Line >= first && p.Line <= last && p.Col > 0 ? p.Col + added[p.Line] : p.Col);
        ReplaceLines(first, last, repl, Shift((_caretLine, _caretColumn)), AnchorPos is { } a ? Shift(a) : null);
    }

    private void UnindentLines(int first, int last)
    {
        var removed = new int[_lines.Length];
        var repl = new List<string>();
        for (int i = first; i <= last; i++)
        {
            string s = _lines[i];
            int n = 0;
            if (s.StartsWith('\t')) n = 1;
            else while (n < _indentSize && n < s.Length && s[n] == ' ') n++;
            removed[i] = n;
            repl.Add(s[n..]);
        }
        (int, int) Shift((int Line, int Col) p) => (p.Line, p.Line >= first && p.Line <= last ? Math.Max(0, p.Col - removed[p.Line]) : p.Col);
        if (removed.Sum() == 0) return;
        ReplaceLines(first, last, repl, Shift((_caretLine, _caretColumn)), AnchorPos is { } a ? Shift(a) : null);
    }

    private void ToggleComment()
    {
        var (first, last) = SelectedLines();
        if (Language.LineComments.Length == 0)
        {
            if (Language.Regions.FirstOrDefault(r => r.Kind == SyntaxKind.Comment) is { } block) ToggleBlockComment(first, last, block);
            return;
        }
        string mark = Language.LineComments[0].TrimEnd();
        var lines = Enumerable.Range(first, last - first + 1).Select(i => _lines[i]).ToList();
        var nonEmpty = lines.Where(l => l.Trim().Length > 0).ToList();
        if (nonEmpty.Count == 0) return;
        bool allCommented = nonEmpty.All(l => l.TrimStart().StartsWith(mark, StringComparison.Ordinal));
        int indent = nonEmpty.Min(l => l.Length - l.TrimStart().Length);
        var delta = new int[_lines.Length];
        var repl = new List<string>();
        for (int k = 0; k < lines.Count; k++)
        {
            string s = lines[k];
            int i = first + k;
            if (s.Trim().Length == 0) { repl.Add(s); continue; }
            if (allCommented)
            {
                int at = s.IndexOf(mark, StringComparison.Ordinal);
                int len = mark.Length + (at + mark.Length < s.Length && s[at + mark.Length] == ' ' ? 1 : 0);
                repl.Add(s.Remove(at, len));
                delta[i] = -len;
            }
            else
            {
                repl.Add(s.Insert(indent, mark + " "));
                delta[i] = mark.Length + 1;
            }
        }
        (int, int) Shift((int Line, int Col) p) => (p.Line, p.Line >= first && p.Line <= last && p.Col >= indent ? Math.Max(indent, p.Col + delta[p.Line]) : p.Col);
        ReplaceLines(first, last, repl, Shift((_caretLine, _caretColumn)), AnchorPos is { } a ? Shift(a) : null);
    }

    /// <summary>Linguagem sem comentario de linha (CSS, HTML): cada linha entre as marcas de bloco.</summary>
    private void ToggleBlockComment(int first, int last, SyntaxRegion block)
    {
        bool Commented(string l) => l.Trim() is var t && t.Length >= block.Open.Length + block.Close.Length
            && t.StartsWith(block.Open, StringComparison.Ordinal) && t.EndsWith(block.Close, StringComparison.Ordinal);
        var lines = _lines[first..(last + 1)];
        if (lines.All(l => l.Trim().Length == 0)) return;
        bool all = lines.All(l => l.Trim().Length == 0 || Commented(l));
        var repl = lines.Select(l =>
        {
            string t = l.Trim(), indent = l[..(l.Length - l.TrimStart().Length)];
            if (t.Length == 0) return l;
            return indent + (all ? t[block.Open.Length..^block.Close.Length].Trim() : $"{block.Open} {t} {block.Close}");
        }).ToList();
        ReplaceLines(first, last, repl, (last, repl[^1].Length), HasSelection ? (first, 0) : null);
    }

    private void DuplicateLines()
    {
        var (first, last) = SelectedLines();
        int n = last - first + 1;
        var block = _lines[first..(last + 1)];
        var anchor = AnchorPos;
        ReplaceLines(first, last, block.Concat(block), (_caretLine + n, _caretColumn), anchor is { } a ? (a.Line + n, a.Col) : null);
    }

    private void DeleteLines()
    {
        var (first, last) = SelectedLines();
        int col = _caretColumn;
        ReplaceLines(first, last, [], (first, col), null);
    }

    private void MoveLines(int dir)
    {
        var (first, last) = SelectedLines();
        if (dir < 0 && first == 0 || dir > 0 && last >= _lines.Length - 1) return;
        var anchor = AnchorPos;
        if (dir < 0)
        {
            var block = _lines[first..(last + 1)].Append(_lines[first - 1]);
            ReplaceLines(first - 1, last, block, (_caretLine - 1, _caretColumn), anchor is { } a ? (a.Line - 1, a.Col) : null);
        }
        else
        {
            var block = new[] { _lines[last + 1] }.Concat(_lines[first..(last + 1)]);
            ReplaceLines(first, last + 1, block, (_caretLine + 1, _caretColumn), anchor is { } a ? (a.Line + 1, a.Col) : null);
        }
    }

    private void NewLineWithIndent()
    {
        string s = _lines[_caretLine];
        int n = 0;
        while (n < s.Length && n < _caretColumn && s[n] is ' ' or '\t') n++;
        ReplaceSelection("\n" + s[..n]);
    }

    private EditorSnapshot CaptureSnapshot() => new(Content, _caretLine, _caretColumn, _selectionStart, _vbar.Value, _hbar.Value);

    private void RestoreSnapshot(EditorSnapshot snapshot)
    {
        SetContent(snapshot.Text);
        _caretLine = Math.Clamp(snapshot.CaretLine, 0, _lines.Length - 1);
        _caretColumn = Math.Clamp(snapshot.CaretColumn, 0, _lines[_caretLine].Length);
        _selectionStart = snapshot.SelectionStart;
        _dirty = true;
        UpdateScroll();
        _vbar.Value = snapshot.VerticalScroll;
        _hbar.Value = snapshot.HorizontalScroll;
        ContentChanged?.Invoke();
        CaretMoved?.Invoke();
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

    // ───────────────────────── busca no arquivo ─────────────────────────
    /// <summary>Destaca todas as ocorrencias (null desliga).</summary>
    public void SetSearch(string? query, bool matchCase)
    {
        _search = string.IsNullOrEmpty(query) ? null : query;
        _searchCase = matchCase;
        Invalidate();
    }

    private static StringComparison Cmp(bool matchCase) => matchCase ? StringComparison.Ordinal : StringComparison.OrdinalIgnoreCase;

    /// <summary>Seleciona a proxima (ou anterior) ocorrencia, dando a volta no arquivo.</summary>
    public bool FindNext(string query, bool matchCase, bool backward = false, bool includeCurrent = false)
    {
        if (query.Length == 0) return false;
        string text = Content;
        var (a, b) = Selection;
        var cmp = Cmp(matchCase);
        int idx;
        if (backward)
        {
            int from = a - 1;
            idx = from >= 0 ? text.LastIndexOf(query, from, cmp) : -1;
            if (idx < 0 || idx + query.Length > a) idx = LastBefore(text, query, a, cmp);
            if (idx < 0) idx = text.LastIndexOf(query, cmp);
        }
        else
        {
            int from = includeCurrent ? a : b;
            idx = from <= text.Length ? text.IndexOf(query, from, cmp) : -1;
            if (idx < 0) idx = text.IndexOf(query, cmp);
        }
        if (idx < 0) return false;
        var p = Pos(idx);
        Select(p.Line + 1, p.Col, query.Length);
        return true;
    }

    private static int LastBefore(string text, string q, int limit, StringComparison cmp)
    {
        int best = -1, i = text.IndexOf(q, cmp);
        while (i >= 0 && i + q.Length <= limit) { best = i; i = text.IndexOf(q, i + 1, cmp); }
        return best;
    }

    /// <summary>(posicao 1-based da ocorrencia selecionada ou 0, total).</summary>
    public (int Index, int Count) MatchInfo(string query, bool matchCase)
    {
        if (query.Length == 0) return (0, 0);
        string text = Content;
        var cmp = Cmp(matchCase);
        var (a, b) = Selection;
        int count = 0, index = 0;
        for (int i = text.IndexOf(query, cmp); i >= 0; i = text.IndexOf(query, i + query.Length, cmp))
        {
            count++;
            if (i == a && b - a == query.Length) index = count;
        }
        return (index, count);
    }

    public bool ReplaceCurrent(string query, string replacement, bool matchCase)
    {
        if (query.Length == 0) return false;
        if (string.Equals(SelectedText, query, Cmp(matchCase))) ReplaceSelection(replacement);
        return FindNext(query, matchCase);
    }

    public int ReplaceAll(string query, string replacement, bool matchCase)
    {
        if (query.Length == 0) return 0;
        string text = Content;
        var cmp = Cmp(matchCase);
        var sb = new StringBuilder();
        int count = 0, last = 0;
        for (int i = text.IndexOf(query, cmp); i >= 0; i = text.IndexOf(query, i + query.Length, cmp))
        {
            sb.Append(text, last, i - last).Append(replacement);
            last = i + query.Length;
            count++;
        }
        if (count == 0) return 0;
        sb.Append(text, last, text.Length - last);
        BeginEdit();
        SetContent(sb.ToString());
        _caretLine = Math.Min(_caretLine, _lines.Length - 1);
        _caretColumn = Math.Min(_caretColumn, _lines[_caretLine].Length);
        _selectionStart = -1;
        EndEdit();
        return count;
    }

    // ───────────────────────── teclado ─────────────────────────
    protected override void OnKeyPress(KeyPressEventArgs e)
    {
        base.OnKeyPress(e);
        if (char.IsControl(e.KeyChar) || (ModifierKeys & (Keys.Control | Keys.Alt)) == Keys.Control) return;
        ReplaceSelection(e.KeyChar.ToString());
        e.Handled = true;
        CharTyped?.Invoke(e.KeyChar);
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (e.Handled) return;
        if (KeyInterceptor != null && KeyInterceptor(e.KeyData))
        {
            e.Handled = e.SuppressKeyPress = true;
            return;
        }
        bool shift = e.Shift, ctrl = e.Control, alt = e.Alt;
        string line = _lines[_caretLine];
        switch (e.KeyCode)
        {
            case Keys.Z when ctrl && shift:
            case Keys.Y when ctrl: Redo(); break;
            case Keys.Z when ctrl: Undo(); break;
            case Keys.A when ctrl:
                _selectionStart = 0;
                _caretLine = _lines.Length - 1;
                _caretColumn = _lines[^1].Length;
                if (_selectionStart == FlatCaret) _selectionStart = -1;
                CaretMoved?.Invoke();
                Invalidate();
                break;
            case Keys.L when ctrl: // seleciona a linha (repetir estende)
            {
                var (first, last) = SelectedLines();
                if (HasSelection) last++;
                _selectionStart = Flat(first, 0);
                if (last + 1 < _lines.Length) { _caretLine = last + 1; _caretColumn = 0; }
                else { _caretLine = _lines.Length - 1; _caretColumn = _lines[^1].Length; }
                EnsureCaretVisible();
                CaretMoved?.Invoke();
                Invalidate();
                break;
            }
            case Keys.D when ctrl: DuplicateLines(); break;
            case Keys.OemMinus when ctrl && shift:
            case Keys.Subtract when ctrl: FoldAtCaret(true); break;
            case Keys.Oemplus when ctrl && shift:
            case Keys.Add when ctrl: FoldAtCaret(false); break;
            case Keys.K when ctrl && shift: DeleteLines(); break;
            case Keys.Up when alt: MoveLines(-1); break;
            case Keys.Down when alt: MoveLines(1); break;
            case Keys.OemQuestion when ctrl:
            case Keys.Divide when ctrl:
            case (Keys)0xC1 when ctrl: // tecla "/" do ABNT2
                ToggleComment();
                break;
            case Keys.Back:
                if (HasSelection) { ReplaceSelection(""); break; }
                if (ctrl)
                {
                    var w = WordLeft(_caretLine, _caretColumn);
                    _selectionStart = Flat(w.Line, w.Col);
                }
                else if (!_useTabs && _caretColumn > 0 && line[.._caretColumn].All(ch => ch == ' '))
                {
                    int n = (_caretColumn - 1) % _indentSize + 1; // volta ate a parada de tab anterior
                    _selectionStart = FlatCaret - n;
                }
                else if (FlatCaret > 0) _selectionStart = FlatCaret - 1;
                if (_selectionStart >= 0) ReplaceSelection("");
                break;
            case Keys.Delete:
                if (HasSelection) { ReplaceSelection(""); break; }
                if (ctrl)
                {
                    var w = WordRight(_caretLine, _caretColumn);
                    _selectionStart = Flat(w.Line, w.Col);
                }
                else if (FlatCaret < Content.Length) _selectionStart = FlatCaret + 1;
                if (_selectionStart >= 0) ReplaceSelection("");
                break;
            case Keys.Enter: NewLineWithIndent(); break;
            case Keys.Tab:
            {
                var (first, last) = SelectedLines();
                if (shift) UnindentLines(first, last);
                else if (HasSelection && last > first) IndentLines(first, last);
                else ReplaceSelection(IndentUnit(VisualCol(line, _caretColumn)));
                break;
            }
            case Keys.Escape:
                if (!HasSelection) return;
                _selectionStart = -1;
                CaretMoved?.Invoke();
                Invalidate();
                break;
            case Keys.V when ctrl:
                if (Clipboard.ContainsText()) ReplaceSelection(Clipboard.GetText());
                break;
            case Keys.C when ctrl:
            case Keys.X when ctrl:
            {
                bool cut = e.KeyCode == Keys.X;
                if (HasSelection)
                {
                    Clipboard.SetText(SelectedText.Replace("\n", Environment.NewLine));
                    if (cut) ReplaceSelection("");
                }
                else
                {
                    // sem selecao: a linha inteira
                    Clipboard.SetText(line + Environment.NewLine);
                    if (cut) DeleteLines();
                }
                break;
            }
            case Keys.Left:
                if (HasSelection && !shift) { var p = Pos(Selection.Start); MoveCaret(p.Line, p.Col, false); break; }
                if (ctrl) { var w = WordLeft(_caretLine, _caretColumn); MoveCaret(w.Line, w.Col, shift); }
                else if (_caretColumn > 0) MoveCaret(_caretLine, _caretColumn - 1, shift);
                else if (_caretLine > 0) MoveCaret(_caretLine - 1, _lines[_caretLine - 1].Length, shift);
                else MoveCaret(0, 0, shift);
                break;
            case Keys.Right:
                if (HasSelection && !shift) { var p = Pos(Selection.End); MoveCaret(p.Line, p.Col, false); break; }
                if (ctrl) { var w = WordRight(_caretLine, _caretColumn); MoveCaret(w.Line, w.Col, shift); }
                else if (_caretColumn < line.Length) MoveCaret(_caretLine, _caretColumn + 1, shift);
                else if (_caretLine < _lines.Length - 1) MoveCaret(_caretLine + 1, 0, shift);
                else MoveCaret(_caretLine, _caretColumn, shift);
                break;
            case Keys.Up:
            case Keys.Down:
            case Keys.PageUp:
            case Keys.PageDown:
            {
                if (ctrl && e.KeyCode is Keys.Up or Keys.Down) { _vbar.Value += e.KeyCode == Keys.Up ? -1 : 1; Invalidate(); break; }
                int step = e.KeyCode is Keys.Up or Keys.Down ? 1 : Math.Max(1, VisibleLines - 1);
                int curRow = Row(_caretLine);
                int targetRow = curRow + (e.KeyCode is Keys.Up or Keys.PageUp ? -step : step);
                if (_desiredVCol < 0) _desiredVCol = VisualCol(line, _caretColumn);
                if (targetRow < 0) { MoveCaret(0, 0, shift); break; }
                if (targetRow > VisibleRowCount - 1) { MoveCaret(_lines.Length - 1, _lines[^1].Length, shift); break; }
                int target = LineOfRow(targetRow);
                if (e.KeyCode is Keys.PageUp or Keys.PageDown) _vbar.Value += targetRow - curRow;
                MoveCaret(target, RawCol(_lines[target], _desiredVCol), shift, keepDesired: true);
                break;
            }
            case Keys.Home:
                if (ctrl) { MoveCaret(0, 0, shift); break; }
                // primeiro o inicio do texto, depois a coluna 0
                int indent = line.Length - line.TrimStart().Length;
                MoveCaret(_caretLine, _caretColumn == indent ? 0 : indent, shift);
                break;
            case Keys.End:
                if (ctrl) MoveCaret(_lines.Length - 1, _lines[^1].Length, shift);
                else MoveCaret(_caretLine, line.Length, shift);
                break;
            default:
                return;
        }
        e.Handled = true;
        e.SuppressKeyPress = true;
    }

    // ───────────────────────── mouse ─────────────────────────
    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus();
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length) return;
        if (e.Button == MouseButtons.Left && e.X < GutterWidth)
        {
            // coluna do marcador: recolher/abrir o bloco que comeca na linha; resto da margem: breakpoint
            if (e.X >= BpCol + NumCol && ToggleFold(line)) return;
            if (!EditorOnly) BreakpointToggled?.Invoke(line);
            return;
        }
        if (e.Button != MouseButtons.Left) return;
        var pos = PositionAt(e.X, e.Y);
        MoveCaret(pos.Line, pos.Column, (ModifierKeys & Keys.Shift) != 0);
        _dragSelecting = true;
        Capture = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (_dragSelecting && e.Button == MouseButtons.Left)
        {
            // arrastar para fora rola o texto
            if (e.Y < 0) _vbar.Value -= 1;
            else if (e.Y > TextBottom) _vbar.Value += 1;
            var pos = PositionAt(e.X, Math.Clamp(e.Y, 0, Math.Max(0, TextBottom - 1)));
            MoveCaret(pos.Line, pos.Column, true);
        }
        bool gutter = e.X < GutterWidth;
        SetPointer(_dragSelecting ? null : CharAt(e.X, e.Y));
        Cursor = !gutter ? Cursors.IBeam : EditorOnly && e.X < BpCol + NumCol ? Cursors.Default : Cursors.Hand;
        int line = LineAt(e.Y);
        if (line == _hoverLine && gutter == _hoverGutter) return;
        _hoverLine = line;
        _hoverGutter = gutter;
        Invalidate(new Rectangle(0, 0, BpCol, ClientSize.Height));
        var tips = (Findings.TryGetValue(line, out var list) ? list : []).Concat(BuildErrors.TryGetValue(line, out var bel) ? bel : []).ToList();
        // no texto, os erros do language server saem na dica dele, no trecho exato
        if (gutter && _diagnostics.TryGetValue(line, out var ds)) tips.AddRange(ds.Select(d => (d.Severity, d.Message)));
        _tip.SetToolTip(this, tips.Count > 0 ? string.Join("\n", tips.Select(f => f.Text)) : null);
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        _hoverLine = -1;
        SetPointer(null);
        Invalidate(new Rectangle(0, 0, BpCol, ClientSize.Height));
        base.OnMouseLeave(e);
    }

    protected override void OnMouseUp(MouseEventArgs e) { _dragSelecting = false; Capture = false; base.OnMouseUp(e); }

    protected override void OnMouseDoubleClick(MouseEventArgs e)
    {
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length || e.X < GutterWidth) return;
        string text = _lines[line - 1];
        int col = RawCol(text, (e.X - TextLeft) / (double)_charW + _hbar.Value);
        if (col >= text.Length || !IsWordChar(text[col])) return;
        int a = col, b = col;
        while (a > 0 && IsWordChar(text[a - 1])) a--;
        while (b < text.Length && IsWordChar(text[b])) b++;
        _dragSelecting = false;
        Select(line, a, b - a);
        WordActivated?.Invoke(text[a..b]);
    }

    protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
    protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }

    // ───────────────────────── pintura ─────────────────────────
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
        int prevIdx = -2;
        int flatStart = 0;
        var searchCmp = Cmp(_searchCase);
        using var hitBrush = new SolidBrush(Theme.Alpha(Theme.Num, 0.22));
        using var hitPen = new Pen(Theme.Alpha(Theme.Num, 0.6));
        for (int k = 0; k < count; k++)
        {
            int idx = LineOfRow(first + k);
            if (idx >= _lines.Length) break;
            int line = idx + 1;
            int y = k * _lineH;
            string raw = _lines[idx];
            if (idx != prevIdx + 1) flatStart = Flat(idx, 0);
            prevIdx = idx;
            int rowFlat = flatStart;
            flatStart += raw.Length + 1;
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
            Color numColor = line == CurrentLine ? Theme.Ink : Focused && idx == _caretLine ? Theme.Mut : Theme.Dim;
            TextRenderer.DrawText(g, num, Font, new Point(numRight - nw, y + textY), numColor, flags);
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
            else if (_hoverGutter && line == _hoverLine && !EditorOnly)
            {
                using var b = new SolidBrush(Theme.Alpha(Theme.Err, 0.4));
                g.FillEllipse(b, cx - d / 2, cy - d / 2, d, d);
            }
            else if (line == FrameMarkerLine)
            {
                var gs = TextRenderer.MeasureText(g, "⧗", Theme.Icon, Size.Empty, flags);
                TextRenderer.DrawText(g, "⧗", Theme.Icon, new Point((int)(cx - gs.Width / 2f), (int)(cy - gs.Height / 2f)), Theme.Acc2, flags);
            }
            else if (CodeLines.Contains(line))
            {
                using var b = new SolidBrush(Theme.Line);
                g.FillEllipse(b, cx - Theme.Sf(1.5), cy - Theme.Sf(1.5), Theme.Sf(3), Theme.Sf(3));
            }
            // marcador: achado (● erro / ▲ aviso) ou ▶ na linha atual
            int mx = BpCol + NumCol;
            Findings.TryGetValue(line, out var fl);
            if (BuildErrors.TryGetValue(line, out var bl)) fl = fl == null ? bl : [.. fl, .. bl];
            _diagnostics.TryGetValue(line, out var dl);
            bool marked = fl != null || dl != null;
            Color sevColor = fl != null && fl.Any(f => f.Severity == "error") || dl != null && dl.Any(d => d.Severity == "error") ? Theme.Err : Theme.Warn;
            if (line == CurrentLine)
            {
                using var b = new SolidBrush(Theme.Acc);
                float ax = mx + Theme.Sf(2), ah = Theme.Sf(5);
                g.FillPolygon(b, [new PointF(ax, cy - ah), new PointF(ax + Theme.Sf(8), cy), new PointF(ax, cy + ah)]);
            }
            else if (marked)
            {
                using var b = new SolidBrush(sevColor);
                float s = Theme.Sf(4.5);
                if (sevColor == Theme.Err) g.FillEllipse(b, mx + Theme.Sf(2), cy - s, 2 * s, 2 * s);
                else g.FillPolygon(b, [new PointF(mx + Theme.Sf(2), cy + s), new PointF(mx + Theme.Sf(2) + 2 * s, cy + s), new PointF(mx + Theme.Sf(2) + s, cy - s)]);
            }
            // bloco recolhivel: triangulo pequeno no canto do marcador (cheio = recolhido)
            bool foldStart = _foldRegions.Any(r => r.Start == idx);
            if (foldStart && !marked && line != CurrentLine)
            {
                bool folded = _folded.Contains(idx);
                if (folded || line == _hoverLine || idx == _caretLine)
                {
                    using var fb = new SolidBrush(folded ? Theme.Acc2 : Theme.Dim);
                    float fx = mx + Theme.Sf(3), fs = Theme.Sf(4);
                    if (folded) g.FillPolygon(fb, [new PointF(fx, cy - fs), new PointF(fx + 1.6f * fs, cy), new PointF(fx, cy + fs)]);
                    else g.FillPolygon(fb, [new PointF(fx, cy - fs * 0.6f), new PointF(fx + 2 * fs, cy - fs * 0.6f), new PointF(fx + fs, cy + fs)]);
                }
            }
            g.SmoothingMode = SmoothingMode.None;
            int codeX = TextLeft - (int)(_hbar.Value * _charW);
            if (foldStart && _folded.Contains(idx))
            {
                var region = _foldRegions.First(r => r.Start == idx);
                string more = $" ⋯ {region.End - region.Start} linhas ";
                int tx = codeX + (int)(ExpandTabs(raw).Length * _charW) + Theme.S(8);
                var sz = TextRenderer.MeasureText(more, Theme.UiTiny);
                var box = new Rectangle(tx, y + (_lineH - sz.Height) / 2, sz.Width, sz.Height);
                using var bb = new SolidBrush(Theme.Alpha(Theme.Acc2, 0.15));
                g.FillRectangle(bb, box);
                TextRenderer.DrawText(g, more, Theme.UiTiny, box, Theme.Acc2, TextFormatFlags.NoPadding | TextFormatFlags.VerticalCenter);
            }
            var oldClip = g.Clip;
            g.SetClip(new Rectangle(gw, y, right - gw, _lineH));
            // erro/aviso do build: sublinhado ondulado do primeiro caractere ao fim do texto da linha
            if (bl != null && raw.Trim().Length > 0)
            {
                int v0 = VisualCol(raw, raw.Length - raw.TrimStart().Length), v1 = VisualCol(raw, raw.TrimEnd().Length);
                DrawWave(g, codeX + v0 * _charW, codeX + v1 * _charW, y, bl.Any(f => f.Severity == "error") ? "error" : "warning");
            }
            // language server: so o trecho (ate o fim da linha se ele continua embaixo); o erro por cima do aviso
            foreach (var diag in dl?.OrderByDescending(d => NeonGrid.SeverityRank(d.Severity)) ?? Enumerable.Empty<LspDiagnostic>())
            {
                int v0 = VisualCol(raw, diag.Col), v1 = VisualCol(raw, diag.EndLine > diag.Line ? raw.Length : diag.EndCol);
                int from = Math.Max(v0, _hbar.Value), to = Math.Min(Math.Max(v1, v0 + 1), _hbar.Value + VisibleCols + 1);
                DrawWave(g, codeX + from * _charW, codeX + to * _charW, y, diag.Severity);
            }
            // ocorrencias da busca
            if (_search != null)
            {
                for (int i = raw.IndexOf(_search, searchCmp); i >= 0; i = raw.IndexOf(_search, i + _search.Length, searchCmp))
                {
                    int v0 = VisualCol(raw, i), v1 = VisualCol(raw, i + _search.Length);
                    var hr = new Rectangle(codeX + (int)(v0 * _charW), y + 1, Math.Max(2, (int)Math.Ceiling((v1 - v0) * _charW)), _lineH - 3);
                    bool current = rowFlat + i == selStart && selEnd - selStart == _search.Length;
                    if (current)
                    {
                        using var cb = new SolidBrush(Theme.Alpha(Theme.Num, 0.45));
                        using var cp = new Pen(Theme.Num, Theme.Sf(1.5));
                        g.FillRectangle(cb, hr);
                        g.DrawRectangle(cp, hr);
                        continue;
                    }
                    g.FillRectangle(hitBrush, hr);
                    g.DrawRectangle(hitPen, hr);
                }
            }
            // selecao (a quebra de linha selecionada aparece como meio caractere)
            if (selEnd > selStart)
            {
                int lo = Math.Max(selStart, rowFlat) - rowFlat;
                int hi = Math.Min(selEnd, rowFlat + raw.Length) - rowFlat;
                bool eol = selEnd > rowFlat + raw.Length && selStart <= rowFlat + raw.Length;
                if (hi > lo || (eol && lo <= raw.Length))
                {
                    int v0 = VisualCol(raw, Math.Max(0, lo)), v1 = VisualCol(raw, Math.Max(0, hi));
                    float w = Math.Max(0, v1 - v0) * _charW + (eol ? _charW * 0.6f : 0);
                    using var selectionBrush = new SolidBrush(Theme.Alpha(Theme.Acc2, Focused ? 0.28 : 0.16));
                    g.FillRectangle(selectionBrush, codeX + (int)(v0 * _charW), y + 1, (int)Math.Ceiling(w), _lineH - 2);
                }
            }
            string shown = ExpandTabs(raw);
            DrawCode(g, idx, shown, codeX, y + textY, flags);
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
                int cx2 = codeX + (int)Math.Round(VisualCol(raw, _caretColumn) * _charW);
                using var caretPen = new Pen(Theme.Ink, Theme.Sf(1.5));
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

    private void DrawWave(Graphics g, float x0, float x1, int y, string severity)
    {
        using var pen = new Pen(Theme.SevColor(severity), Theme.Sf(1.2));
        var points = new List<PointF>();
        float step = Theme.Sf(2.5), wy = y + _lineH - Theme.Sf(3);
        for (float x = x0; x <= x1; x += step) points.Add(new PointF(x, wy + ((int)((x - x0) / step) % 2 == 0 ? 0 : Theme.Sf(2))));
        if (points.Count < 2) return;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.DrawLines(pen, points.ToArray());
        g.SmoothingMode = SmoothingMode.None;
    }

    /// <summary>Linha atual: no Synthwave, gradiente magenta→ciano com filetes e o rastro de luz a cada passo; nos outros
    /// temas, fundo liso.</summary>
    private void DrawCurrentRow(Graphics g, Rectangle r, double now)
    {
        if (!Theme.Neon)
        {
            using var flat = new SolidBrush(Theme.Cur);
            g.FillRectangle(flat, r);
            return;
        }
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

    /// <summary>Linha maior que isto (arquivo minificado) sai sem cor, e so a parte visivel.</summary>
    private const int LongLine = 5000;

    private void DrawCode(Graphics g, int line, string text, int x, int y, TextFormatFlags flags)
    {
        if (text.Length > LongLine)
        {
            int from = Math.Clamp(_hbar.Value, 0, text.Length), n = Math.Min(VisibleCols + 2, text.Length - from);
            TextRenderer.DrawText(g, text.Substring(from, n), Font, new Point(x + (int)Math.Round(_charW * from), y), Theme.Ink, flags);
            return;
        }
        foreach (var (index, token, c, style) in _isAsm ? Colorize(text, true) : Colorize(text, Language, _states[line]))
        {
            Font f = style switch { 1 => _italic, 2 => _semi, 3 => _bold, _ => Font };
            TextRenderer.DrawText(g, token, f, new Point(x + (int)Math.Round(_charW * index), y), c, flags);
        }
    }

    /// <summary>Destaque de uma linha (NASM ou C): tokens visiveis com cor e estilo
    /// (0 normal, 1 italico, 2 semi, 3 negrito). Usado pelo editor e pelos blocos de codigo da documentacao.</summary>
    public static IEnumerable<(int Index, string Text, Color Color, int Style)> Colorize(string text, bool asm)
    {
        if (!asm)
        {
            foreach (var t in Colorize(text, Language.C, 0)) yield return t;
            yield break;
        }
        bool firstId = true;
        foreach (Match m in Token.Matches(text))
        {
            Color c = Theme.Ink;
            int style = 0;
            if (m.Groups["com"].Success) { c = Theme.Dim; style = 1; }
            else if (m.Groups["str"].Success) c = Theme.Str;
            else if (m.Groups["num"].Success) c = Theme.Num;
            else if (m.Groups["id"].Success)
            {
                string w = m.Value;
                bool isLabelDef = firstId && text[(m.Index + m.Length)..].TrimStart().StartsWith(':');
                if (w.StartsWith('%')) c = Theme.Lab;
                else if (Directives.Contains(w.ToLowerInvariant())) c = firstId ? Theme.Lab : Theme.Mut;
                else if (Registers.Contains(w)) c = Theme.Acc;
                else if (isLabelDef) { c = Theme.Lab; style = 3; }
                else if (firstId) { c = Theme.Acc2; style = 2; }
                else if (w.StartsWith('.')) c = Theme.Lab;
                firstId = false;
            }
            else if (m.Value is "[" or "]") c = Theme.Mut;
            if (m.Value.Trim().Length == 0) continue;
            yield return (m.Index, m.Value, c, style);
        }
    }

    /// <summary>Destaque de uma linha nas outras linguagens, com o estado que a linha anterior deixou.</summary>
    internal static IEnumerable<(int Index, string Text, Color Color, int Style)> Colorize(string text, Language language, int state)
    {
        var tokens = new List<SyntaxToken>();
        language.Lex(text, state, tokens);
        foreach (var t in tokens)
        {
            var (color, style) = t.Kind switch
            {
                SyntaxKind.Comment => (Theme.Dim, 1),
                SyntaxKind.String => (Theme.Str, 0),
                SyntaxKind.Number => (Theme.Num, 0),
                SyntaxKind.Keyword => (Theme.Acc2, 2),
                SyntaxKind.Key => (Theme.Acc2, 0),
                SyntaxKind.Directive => (Theme.Lab, 0),
                SyntaxKind.Heading => (Theme.Lab, 3),
                SyntaxKind.Bracket => (Theme.Mut, 0),
                _ => (Theme.Ink, 0),
            };
            yield return (t.Index, text.Substring(t.Index, t.Length), color, style);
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
