using System.ComponentModel;
using System.Diagnostics;
using System.Drawing.Drawing2D;
using System.Text;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Pagina da documentacao offline pintada a mao (modelo de blocos do asmdbg/docs): titulos,
/// paragrafos com spans (texto, codigo, italico, negrito, link), listas, tabelas e blocos de codigo com
/// destaque e botao de copiar. Sem WebView: layout proprio, quebra de linha por palavra.</summary>
public sealed class DocPageView : ScrollPainted
{
    private sealed record Run(Rectangle R, string Text, Font Font, Color Color, string? Link, bool Code);
    /// <summary>Bloco de codigo; exemplo de chamada tem abas por variante (C/NASM) e nota de variante ausente.</summary>
    private sealed record CodeBox(Rectangle R, Rectangle Copy, string Lang, string[] Lines, int CodeTop, string[] Visual,
                                  List<(Rectangle R, string Lang)>? Tabs = null, string? Note = null);
    private sealed record Rule(Rectangle R, Color Color, bool Fill);

    private JsonObject? _page;
    private readonly List<Run> _runs = [];
    private readonly List<CodeBox> _codes = [];
    private readonly List<Rule> _rules = [];
    private readonly Dictionary<string, int> _anchors = new(StringComparer.Ordinal);
    private readonly Dictionary<(Font, string), int> _widths = [];
    private int _layoutWidth = -1, _contentH;
    private string? _hoverLink;
    private int _hoverCode = -1;
    private int _copiedBox = -1;
    private double _copiedAt;

    /// <summary>Clique num link: "pagina#ancora", "#ancora" (na mesma pagina) ou URL.</summary>
    public event Action<string>? LinkClicked;

    public DocPageView()
    {
        BackColor = Theme.Panel;
        Theme.ExampleLangChanged += OnExampleLangChanged;
        Disposed += (_, _) => Theme.ExampleLangChanged -= OnExampleLangChanged;
        var menu = Theme.MakeMenu();
        menu.Items.Add("Copiar texto da página", null, (_, _) => { string t = PlainText; if (t.Length > 0) Clipboard.SetText(t); });
        ContextMenuStrip = menu;
    }

    public string PageId => _page?["id"]?.GetValue<string>() ?? "";
    public string PageTitle => _page?["title"]?.GetValue<string>() ?? "";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Scroll { get => ScrollY; set { EnsureLayout(); VBar.Value = Math.Clamp(value, 0, Math.Max(0, VBar.Maximum - VBar.LargeChange + 1)); Invalidate(); } }

    public void SetPage(JsonObject? page, string? anchor = null, int scroll = 0)
    {
        _page = page;
        _layoutWidth = -1;
        _hoverLink = null;
        _copiedBox = -1;
        EnsureLayout();
        if (!string.IsNullOrEmpty(anchor) && ScrollToAnchor(anchor)) return;
        Scroll = scroll;
    }

    public bool ScrollToAnchor(string anchor)
    {
        EnsureLayout();
        if (!_anchors.TryGetValue(anchor, out int y)) return false;
        Scroll = Math.Max(0, y - Theme.S(8));
        return true;
    }

    /// <summary>Seletor C/NASM mudou (aqui ou em outra pagina): refaz o layout mantendo a rolagem.</summary>
    private void OnExampleLangChanged()
    {
        int keep = ScrollY;
        _layoutWidth = -1;
        EnsureLayout();
        Scroll = keep;
        Invalidate();
    }

    /// <summary>Aba C/NASM de um exemplo no ponto (coordenadas do controle), ou null.</summary>
    public string? ExampleTabAt(Point p)
    {
        EnsureLayout();
        var q = new Point(p.X, p.Y + ScrollY);
        foreach (var cb in _codes)
            if (cb.Tabs != null)
                foreach (var (r, l) in cb.Tabs)
                    if (r.Contains(q)) return l;
        return null;
    }

    /// <summary>Ponto (coordenadas do controle) da aba de uma linguagem no primeiro exemplo; para testes.</summary>
    public Point? ExampleTabPoint(string lang)
    {
        EnsureLayout();
        foreach (var cb in _codes)
            if (cb.Tabs != null)
                foreach (var (r, l) in cb.Tabs)
                    if (l == lang) return new Point(r.X + r.Width / 2, r.Y + r.Height / 2 - ScrollY);
        return null;
    }

    public string CodeBlockLang(int i) { EnsureLayout(); return _codes[i].Lang; }
    public string? CodeBlockNote(int i) { EnsureLayout(); return _codes[i].Note; }

    // ------------------------------------------------------------ consultas (testes)
    public IReadOnlyCollection<string> Anchors { get { EnsureLayout(); return _anchors.Keys; } }
    public int AnchorY(string id) { EnsureLayout(); return _anchors.TryGetValue(id, out int y) ? y : -1; }
    public IReadOnlyList<string> Links { get { EnsureLayout(); return _runs.Where(r => r.Link != null).Select(r => r.Link!).Distinct().ToList(); } }
    public int CodeBlockCount { get { EnsureLayout(); return _codes.Count; } }
    public string CodeBlockText(int i) { EnsureLayout(); return string.Join(Environment.NewLine, _codes[i].Lines); }
    public int ContentHeight { get { EnsureLayout(); return _contentH; } }

    /// <summary>Link no ponto (coordenadas do controle) ou null.</summary>
    public string? LinkAt(Point p)
    {
        EnsureLayout();
        var q = new Point(p.X, p.Y + ScrollY);
        foreach (var r in _runs) if (r.Link != null && r.R.Contains(q)) return r.Link;
        return null;
    }

    /// <summary>Indice do bloco de codigo cujo botao de copiar esta no ponto, ou -1.</summary>
    public int CopyButtonAt(Point p)
    {
        EnsureLayout();
        var q = new Point(p.X, p.Y + ScrollY);
        for (int i = 0; i < _codes.Count; i++) if (_codes[i].Copy.Contains(q)) return i;
        return -1;
    }

    /// <summary>Ponto (coordenadas da pagina) dentro do primeiro trecho com esse link; para testes.</summary>
    public Point? LinkPoint(string link)
    {
        EnsureLayout();
        var r = _runs.FirstOrDefault(x => x.Link == link);
        return r == null ? null : new Point(r.R.X + r.R.Width / 2, r.R.Y + r.R.Height / 2 - ScrollY);
    }

    public string PlainText
    {
        get
        {
            if (_page == null) return "";
            var sb = new StringBuilder();
            AppendText(sb, _page["blocks"] as JsonArray, "");
            return sb.ToString().TrimEnd();
        }
    }

    private static void AppendText(StringBuilder sb, JsonArray? blocks, string indent)
    {
        if (blocks == null) return;
        foreach (var b in blocks.OfType<JsonObject>())
        {
            switch (b["t"]?.GetValue<string>())
            {
                case "h" or "p": sb.Append(indent).AppendLine(SpansText(b["spans"] as JsonArray)); break;
                case "code": sb.AppendLine(b["text"]?.GetValue<string>()); break;
                case "example":
                {
                    var (lang, text, _) = ExampleVariant(b);
                    sb.AppendLine(text);
                    foreach (var n in ((b["notes"] as JsonObject)?[lang] as JsonArray ?? []).OfType<JsonArray>())
                        sb.Append(indent).Append("Note: ").AppendLine(SpansText(n));
                    break;
                }
                case "list":
                {
                    var labels = b["labels"] as JsonArray;
                    int n = 0;
                    foreach (var item in (b["items"] as JsonArray ?? []).OfType<JsonArray>())
                    {
                        string mark = labels != null ? (labels.Count > n ? labels[n]?.GetValue<string>() ?? "" : "") : "-";
                        var sub = new StringBuilder();
                        AppendText(sub, item, indent + "  ");
                        sb.Append(indent).Append(mark.Length > 0 ? mark + " " : "").Append(sub.ToString().TrimStart());
                        n++;
                    }
                    break;
                }
                case "table":
                    foreach (var row in (b["rows"] as JsonArray ?? []).OfType<JsonArray>())
                        sb.Append(indent).AppendLine(string.Join("\t", row.OfType<JsonArray>().Select(SpansText)));
                    break;
            }
        }
    }

    /// <summary>Variante mostrada de um bloco "example": a escolhida no seletor global, ou a
    /// primeira que existir (com a nota de por que falta a escolhida).</summary>
    private static (string Lang, string Text, string? Note) ExampleVariant(JsonObject b)
    {
        var variants = (b["variants"] as JsonArray ?? []).OfType<JsonObject>()
            .Select(v => (Lang: v["lang"]?.GetValue<string>() ?? "c", Text: v["text"]?.GetValue<string>() ?? "")).ToList();
        if (variants.Count == 0) return ("c", "", null);
        string want = Theme.DocsExampleLang;
        var hit = variants.FirstOrDefault(v => v.Lang == want);
        if (hit.Text != null) return (hit.Lang, hit.Text, null);
        string? why = (b["missing"] as JsonObject)?[want]?.GetValue<string>();
        string note = want == "nasm"
            ? (why == "inline" ? "Sem exemplo NASM: função inline do header (não há símbolo para chamar)." : "Sem exemplo NASM para esta função.")
            : "Sem exemplo C.";
        return (variants[0].Lang, variants[0].Text, note);
    }

    /// <summary>Linguagens disponiveis no exemplo (abas), na ordem C, NASM.</summary>
    private static List<string> ExampleLangs(JsonObject b) =>
        (b["variants"] as JsonArray ?? []).OfType<JsonObject>().Select(v => v["lang"]?.GetValue<string>() ?? "c").ToList();

    private static string SpansText(JsonArray? spans) => string.Concat((spans ?? []).OfType<JsonObject>().Select(s => s["x"]?.GetValue<string>() ?? ""));

    // ------------------------------------------------------------ layout
    private static int Pad => Theme.S(22);
    private static int MaxTextW => Theme.S(860);

    protected override void OnResize(EventArgs e)
    {
        base.OnResize(e);
        Invalidate();
    }

    private void EnsureLayout()
    {
        int w = Math.Max(Theme.S(200), Width - VBar.Width);
        if (w == _layoutWidth) return;
        _layoutWidth = w;
        _runs.Clear(); _codes.Clear(); _rules.Clear(); _anchors.Clear();
        int y = Theme.S(16);
        if (_page != null)
        {
            int width = Math.Min(MaxTextW, w - 2 * Pad);
            y = LayoutBlocks(_page["blocks"] as JsonArray, Pad, width, y);
        }
        _contentH = y + Theme.S(24);
        SetContentHeight(_contentH);
    }

    private int Measure(string s, Font f)
    {
        if (s.Length == 0) return 0;
        if (_widths.TryGetValue((f, s), out int w)) return w;
        w = TextRenderer.MeasureText(s, f, new Size(int.MaxValue, int.MaxValue), TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix).Width;
        if (_widths.Count > 50000) _widths.Clear();
        _widths[(f, s)] = w;
        return w;
    }

    private int SpaceW(Font f) => Math.Max(1, Measure("a a", f) - Measure("aa", f));
    private static int LineH(Font f) => (int)Math.Ceiling(f.GetHeight() * 1.18);
    private static float Ascent(Font f) => f.Size * f.FontFamily.GetCellAscent(f.Style) / f.FontFamily.GetEmHeight(f.Style);

    private int LayoutBlocks(JsonArray? blocks, int x, int width, int y)
    {
        if (blocks == null) return y;
        bool first = true;
        foreach (var b in blocks.OfType<JsonObject>())
        {
            string t = b["t"]?.GetValue<string>() ?? "";
            switch (t)
            {
                case "h":
                {
                    int level = b["level"]?.GetValue<int>() ?? 2;
                    var font = level <= 1 ? Theme.DocH1 : level == 2 ? Theme.DocH2 : Theme.DocH3;
                    if (!first) y += level <= 1 ? Theme.S(18) : Theme.S(16);
                    string id = b["id"]?.GetValue<string>() ?? "";
                    if (id.Length > 0) _anchors.TryAdd(id, y);
                    y = LayoutSpans(b["spans"] as JsonArray, x, width, y, font, level <= 1 ? Theme.Ink : Theme.Acc2, heading: true);
                    if (level <= 1)
                    {
                        y += Theme.S(6);
                        _rules.Add(new Rule(new Rectangle(x, y, width, 1), Theme.Line, true));
                        y += Theme.S(10);
                    }
                    else y += Theme.S(6);
                    break;
                }
                case "p":
                    if (!first) y += Theme.S(8);
                    y = LayoutSpans(b["spans"] as JsonArray, x, width, y, Theme.DocText, Theme.Ink, heading: false);
                    break;
                case "list":
                {
                    if (!first) y += Theme.S(6);
                    bool ordered = b["ordered"]?.GetValue<bool>() ?? false;
                    var labels = (b["labels"] as JsonArray)?.Select(l => l?.GetValue<string>() ?? "").ToList();
                    var items = (b["items"] as JsonArray ?? []).OfType<JsonArray>().ToList();
                    int indent = Theme.S(22);
                    if (labels != null)
                        indent = Math.Max(Theme.S(18), labels.Select(l => l.Length == 0 ? 0 : Measure(l, Theme.DocBold) + Theme.S(10)).DefaultIfEmpty(0).Max());
                    for (int n = 0; n < items.Count; n++)
                    {
                        string mark = labels != null ? (n < labels.Count ? labels[n] : "") : ordered ? (n + 1) + "." : "•";
                        if (mark.Length > 0)
                        {
                            var mf = labels != null ? Theme.DocBold : Theme.DocText;
                            int mw = Measure(mark, mf);
                            int mx = labels != null ? x : x + indent - mw - Theme.S(8);
                            _runs.Add(new Run(new Rectangle(mx, y, mw + 2, LineH(Theme.DocText)), mark, mf, labels != null ? Theme.Acc2 : Theme.Acc, null, false));
                        }
                        y = LayoutBlocks(items[n], x + indent, width - indent, y) + Theme.S(4);
                    }
                    break;
                }
                case "code":
                {
                    if (!first) y += Theme.S(10);
                    string text = b["text"]?.GetValue<string>() ?? "";
                    y = LayoutCode(x, width, y, b["lang"]?.GetValue<string>() ?? "text", text, null, null);
                    break;
                }
                case "example":
                {
                    if (!first) y += Theme.S(10);
                    var (lang, text, note) = ExampleVariant(b);
                    y = LayoutCode(x, width, y, lang, text, ExampleLangs(b), note, (b["notes"] as JsonObject)?[lang] as JsonArray);
                    break;
                }
                case "table":
                    if (!first) y += Theme.S(10);
                    y = LayoutTable(b, x, width, y);
                    break;
            }
            first = false;
        }
        return y;
    }

    private static int TabH => Theme.S(26);

    private int LayoutCode(int x, int width, int y, string lang, string text, List<string>? tabs, string? note, JsonArray? notes = null)
    {
        var lines = text.Replace("\r\n", "\n").Split('\n').Select(CodeView.ExpandTabs).ToArray();
        int lh = LineH(Theme.DocCode);
        int head = tabs != null ? TabH + (note != null ? LineH(Theme.UiSmall) + Theme.S(4) : 0) : 0;
        // quebra suave das linhas longas (fonte monoespacada): a copia continua com as linhas originais
        int maxChars = Math.Max(20, (width - Theme.S(24)) / Math.Max(1, Measure("M", Theme.DocCode)));
        var visual = new List<string>();
        foreach (var l in lines)
        {
            if (l.Length <= maxChars) { visual.Add(l); continue; }
            int indent = Math.Min(l.Length - l.TrimStart().Length + 4, maxChars / 2);
            string rest = l;
            bool firstPart = true;
            while (rest.Length > 0)
            {
                int room = firstPart ? maxChars : maxChars - indent;
                int cut = rest.Length <= room ? rest.Length : rest.LastIndexOf(' ', room - 1) is int sp && sp > room / 3 ? sp + 1 : room;
                visual.Add((firstPart ? "" : new string(' ', indent)) + rest[..cut].TrimEnd());
                rest = rest[cut..];
                firstPart = false;
            }
        }
        int h = head + visual.Count * lh + Theme.S(20);
        // notas da variante (ex.: quando "wrt ..plt" pode ser omitido), dentro da caixa, abaixo do codigo
        var noteList = (notes ?? []).OfType<JsonArray>().ToList();
        if (noteList.Count > 0)
        {
            int ny = y + h + Theme.S(2);
            foreach (var spans in noteList)
            {
                var withLabel = new JsonArray { new JsonObject { ["x"] = "Note: ", ["f"] = "b" } };
                foreach (var sp in spans) withLabel.Add(sp?.DeepClone());
                ny = LayoutSpans(withLabel, x + Theme.S(12), width - Theme.S(24), ny + Theme.S(6), Theme.DocText, Theme.Mut, heading: false);
            }
            h = ny - y + Theme.S(10);
        }
        var box = new Rectangle(x, y, width, h);
        int cw = Measure("Copiar", Theme.UiTiny) + Theme.S(14);
        var copy = new Rectangle(box.Right - cw - Theme.S(6), y + Theme.S(4), cw, Theme.S(20));
        List<(Rectangle, string)>? tabRects = null;
        if (tabs != null)
        {
            tabRects = [];
            int tx = x + Theme.S(8);
            foreach (var l in new[] { "c", "nasm" })
            {
                int tw = Measure(LangLabel(l), Theme.UiSmall) + Theme.S(18);
                tabRects.Add((new Rectangle(tx, y + Theme.S(3), tw, TabH - Theme.S(5)), l));
                tx += tw + Theme.S(4);
            }
        }
        _codes.Add(new CodeBox(box, copy, lang, lines, y + head, visual.ToArray(), tabRects, note));
        return y + h;
    }

    private static string LangLabel(string lang) => lang == "nasm" ? "NASM" : "C";

    private int LayoutTable(JsonObject b, int x, int width, int y)
    {
        var rows = (b["rows"] as JsonArray ?? []).OfType<JsonArray>().ToList();
        if (rows.Count == 0) return y;
        bool header = b["header"]?.GetValue<bool>() ?? false;
        int cols = rows.Max(r => r.Count);
        // largura de cada coluna proporcional ao texto mais longo (minimo 12%)
        var want = new double[cols];
        foreach (var r in rows)
            for (int c = 0; c < r.Count; c++)
                want[c] = Math.Max(want[c], Math.Min(Theme.S(420), Measure(SpansText(r[c] as JsonArray), Theme.DocText)) + Theme.S(20));
        double total = want.Sum();
        var cw = want.Select(v => Math.Max(width * 0.12, v / total * width)).ToArray();
        double scale = width / cw.Sum();
        int cellPad = Theme.S(8);
        for (int ri = 0; ri < rows.Count; ri++)
        {
            int cx = x, rowBottom = y;
            for (int c = 0; c < cols; c++)
            {
                int w = (int)(cw[c] * scale);
                var spans = c < rows[ri].Count ? rows[ri][c] as JsonArray : null;
                bool bold = header && ri == 0;
                int bottom = LayoutSpans(spans, cx + cellPad, w - 2 * cellPad, y + Theme.S(5), bold ? Theme.DocBold : Theme.DocText, bold ? Theme.Acc2 : Theme.Ink, heading: false);
                rowBottom = Math.Max(rowBottom, bottom + Theme.S(5));
                cx += w;
            }
            if (header && ri == 0) _rules.Insert(0, new Rule(new Rectangle(x, y, width, rowBottom - y), Theme.Panel2, true));
            _rules.Add(new Rule(new Rectangle(x, rowBottom, width, 1), Theme.RowLine, true));
            y = rowBottom;
        }
        return y;
    }

    /// <summary>Quebra os spans em linhas por palavra; trechos de codigo e links viram Runs separados.</summary>
    private int LayoutSpans(JsonArray? spans, int x0, int width, int y, Font baseFont, Color baseColor, bool heading)
    {
        if (spans == null) return y;
        int lh = LineH(baseFont);
        int cx = x0;
        int right = x0 + Math.Max(Theme.S(40), width);
        bool lineHasContent = false;
        foreach (var s in spans.OfType<JsonObject>())
        {
            string text = s["x"]?.GetValue<string>() ?? "";
            string f = s["f"]?.GetValue<string>() ?? "";
            string? link = s["l"]?.GetValue<string>();
            bool code = f == "c";
            if (code && text.Length <= 40) text = text.Replace(' ', '\u00a0');   // trecho curto de codigo nao quebra no meio
            Font font = code ? (heading ? Theme.DocCodeBold : Theme.DocCode)
                : f == "i" ? (heading ? baseFont : Theme.DocItalic)
                : f == "b" ? (heading ? baseFont : Theme.DocBold)
                : baseFont;
            Color color = link != null ? Theme.Acc2 : code ? (heading ? Theme.Lab : Theme.Str) : baseColor;
            int sp = SpaceW(font);
            int yOff = (int)Math.Round(Ascent(baseFont) - Ascent(font));   // mesma linha de base do texto
            // tokens: palavras e espacos
            int i = 0;
            while (i < text.Length)
            {
                if (text[i] == '\n') { cx = x0; y += lh; lineHasContent = false; i++; continue; }
                if (text[i] == ' ')
                {
                    if (lineHasContent) cx += sp;
                    i++;
                    continue;
                }
                int j = i;
                while (j < text.Length && text[j] != ' ' && text[j] != '\n') j++;
                string word = text[i..j];
                int ww = Measure(word, font);
                if (lineHasContent && cx + ww > right)
                {
                    cx = x0;
                    y += lh;
                    lineHasContent = false;
                }
                // palavra maior que a linha: corta por caractere
                while (ww > right - x0 && word.Length > 1)
                {
                    int k = word.Length - 1;
                    while (k > 1 && Measure(word[..k], font) > right - cx) k--;
                    _runs.Add(new Run(new Rectangle(cx, y + yOff, Measure(word[..k], font), LineH(font)), word[..k], font, color, link, code));
                    word = word[k..];
                    ww = Measure(word, font);
                    cx = x0;
                    y += lh;
                }
                _runs.Add(new Run(new Rectangle(cx, y + yOff, ww, LineH(font)), word, font, color, link, code));
                cx += ww;
                lineHasContent = true;
                i = j;
            }
        }
        return y + (lineHasContent || cx > x0 ? lh : 0);
    }

    // ------------------------------------------------------------ pintura
    protected override void OnPaint(PaintEventArgs e)
    {
        EnsureLayout();
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        int dy = -ScrollY;
        var clip = e.ClipRectangle;
        if (_page == null) return;
        foreach (var r in _rules)
        {
            var rr = new Rectangle(r.R.X, r.R.Y + dy, r.R.Width, r.R.Height);
            if (!rr.IntersectsWith(clip) && rr.Height > 0) continue;
            if (r.Fill && rr.Height > 0) { using var br = new SolidBrush(r.Color); g.FillRectangle(br, rr); }
        }
        g.SmoothingMode = SmoothingMode.AntiAlias;
        for (int i = 0; i < _codes.Count; i++)
        {
            var cb = _codes[i];
            var box = new Rectangle(cb.R.X, cb.R.Y + dy, cb.R.Width, cb.R.Height);
            if (!box.IntersectsWith(clip)) continue;
            Theme.FillRound(g, Theme.Bg, new RectangleF(box.X + 0.5f, box.Y + 0.5f, box.Width - 1, box.Height - 1), Theme.S(6));
            Theme.DrawRound(g, Theme.Line, new RectangleF(box.X + 0.5f, box.Y + 0.5f, box.Width - 1, box.Height - 1), Theme.S(6));
            int lh = LineH(Theme.DocCode);
            int cw = Measure("M", Theme.DocCode);
            bool asm = cb.Lang == "nasm", colored = cb.Lang is "nasm" or "c";
            int codeTop = cb.CodeTop + dy;
            if (cb.Tabs != null)
            {
                using (var pen = new Pen(Theme.Line))
                    g.DrawLine(pen, box.X + 1, cb.R.Y + dy + TabH, box.Right - 2, cb.R.Y + dy + TabH);
                foreach (var (tr, l) in cb.Tabs)
                {
                    var r = new Rectangle(tr.X, tr.Y + dy, tr.Width, tr.Height);
                    bool on = l == Theme.DocsExampleLang;
                    if (on) Theme.FillRound(g, Theme.Panel2, r, Theme.S(4));
                    Theme.DrawRound(g, on ? Theme.Acc2 : Theme.Line, r, Theme.S(4));
                    Theme.Text(g, LangLabel(l), Theme.UiSmall, on ? Theme.Acc2 : Theme.Mut, r, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                }
                if (cb.Note != null)
                    TextRenderer.DrawText(g, cb.Note, Theme.UiSmall, new Point(box.X + Theme.S(12), cb.R.Y + dy + TabH + Theme.S(4)), Theme.Warn, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
            }
            var old = g.Clip;
            g.SetClip(Rectangle.Inflate(box, -Theme.S(4), -Theme.S(2)));
            for (int l = 0; l < cb.Visual.Length; l++)
            {
                int ly = codeTop + Theme.S(10) + l * lh;
                if (ly > clip.Bottom || ly + lh < clip.Top) continue;
                int lx = box.X + Theme.S(12);
                if (!colored)
                {
                    TextRenderer.DrawText(g, cb.Visual[l], Theme.DocCode, new Point(lx, ly), cb.Lang == "shell" ? Theme.Str : Theme.Ink, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
                    continue;
                }
                foreach (var (index, token, color, style) in CodeView.Colorize(cb.Visual[l], asm))
                {
                    Font f = style switch { 1 => Theme.DocCodeItalic, 2 => Theme.DocCodeSemi, 3 => Theme.DocCodeBold, _ => Theme.DocCode };
                    TextRenderer.DrawText(g, token, f, new Point(lx + cw * index, ly), color, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
                }
            }
            g.Clip = old;
            var copy = new Rectangle(cb.Copy.X, cb.Copy.Y + dy, cb.Copy.Width, cb.Copy.Height);
            bool copied = i == _copiedBox && Theme.Time - _copiedAt < 1.5;
            if (!copied && i != _hoverCode && cb.Tabs == null) continue;   // "Copiar" so com o mouse sobre o bloco
            Theme.FillRound(g, Theme.Panel2, copy, Theme.S(4));
            Theme.DrawRound(g, copied ? Theme.Ok : Theme.Line, copy, Theme.S(4));
            Theme.Text(g, copied ? "Copiado" : "Copiar", Theme.UiTiny, copied ? Theme.Ok : Theme.Mut, copy, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        }
        foreach (var r in _runs)
        {
            var rr = new Rectangle(r.R.X, r.R.Y + dy, r.R.Width, r.R.Height);
            if (!rr.IntersectsWith(clip)) continue;
            if (r.Code && r.Link == null && r.Font != Theme.DocCodeBold)
            {
                using var br = new SolidBrush(Theme.Alpha(Theme.Line, 0.55));
                g.FillRectangle(br, Rectangle.Inflate(rr, Theme.S(2), 0));
            }
            TextRenderer.DrawText(g, r.Text, r.Font, new Point(rr.X, rr.Y), r.Color, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
            if (r.Link != null && r.Link == _hoverLink)
            {
                using var pen = new Pen(r.Color);
                g.DrawLine(pen, rr.X, rr.Bottom - Theme.S(2), rr.Right, rr.Bottom - Theme.S(2));
            }
        }
    }

    // ------------------------------------------------------------ mouse
    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        string? link = LinkAt(e.Location);
        bool overCopy = CopyButtonAt(e.Location) >= 0 || ExampleTabAt(e.Location) != null;
        int hc = -1;
        var q = new Point(e.X, e.Y + ScrollY);
        for (int k = 0; k < _codes.Count; k++) if (_codes[k].R.Contains(q)) { hc = k; break; }
        if (hc != _hoverCode) { _hoverCode = hc; Invalidate(); }
        Cursor = link != null || overCopy ? Cursors.Hand : Cursors.Default;
        if (link != _hoverLink) { _hoverLink = link; Invalidate(); }
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        base.OnMouseLeave(e);
        if (_hoverLink != null || _hoverCode >= 0) { _hoverLink = null; _hoverCode = -1; Invalidate(); }
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        Focus();
        if (e.Button != MouseButtons.Left) return;
        string? tab = ExampleTabAt(e.Location);
        if (tab != null)
        {
            Theme.DocsExampleLang = tab;   // global: todas as paginas trocam
            return;
        }
        int box = CopyButtonAt(e.Location);
        if (box >= 0)
        {
            Clipboard.SetText(CodeBlockText(box));
            _copiedBox = box;
            _copiedAt = Theme.Time;
            Invalidate();
            var t = new System.Windows.Forms.Timer { Interval = 1600 };
            t.Tick += (_, _) => { t.Dispose(); Invalidate(); };
            t.Start();
            return;
        }
        string? link = LinkAt(e.Location);
        if (link != null) LinkClicked?.Invoke(link);
    }

    protected override bool IsInputKey(Keys keyData) => keyData is Keys.Up or Keys.Down or Keys.PageUp or Keys.PageDown or Keys.Home or Keys.End || base.IsInputKey(keyData);

    protected override void OnKeyDown(KeyEventArgs e)
    {
        int line = LineH(Theme.DocText);
        int? to = e.KeyCode switch
        {
            Keys.Down => ScrollY + line * 2,
            Keys.Up => ScrollY - line * 2,
            Keys.PageDown or Keys.Space => ScrollY + Height - line * 2,
            Keys.PageUp => ScrollY - Height + line * 2,
            Keys.Home => 0,
            Keys.End => int.MaxValue / 2,
            _ => null,
        };
        if (to != null) { Scroll = to.Value; e.Handled = true; return; }
        base.OnKeyDown(e);
    }
}

/// <summary>Aba Docs: busca incremental, lista de resultados, pagina, voltar/avancar e licencas.
/// Fala com o servidor (docs_status/docs_search/docs_page/docs_lookup) pelo delegado <c>call</c>.</summary>
public sealed class DocsPanel : Panel
{
    public delegate Task<JsonNode?> CallFn(string cmd, object? args);

    private readonly Func<CallFn?> _call;
    private readonly TextBox _query = new();
    private readonly Field _queryField;
    private readonly NeonButton _back = new("◀", ""), _fwd = new("▶", ""), _home = new("⌂", ""), _lic = new("", "Licenças"), _install = new("⬇", "Instalar documentação");
    private readonly NeonGrid _results = new();
    private readonly DocPageView _view = new();
    private readonly System.Windows.Forms.Timer _debounce = new() { Interval = 160 };
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private readonly List<(string Id, string Anchor, int Scroll)> _history = [];
    private int _hist = -1;
    private int _searchSeq;
    private bool _syncingSelection;
    private bool? _installed;

    /// <summary>Fontes que o indice instalado ainda nao tem (docs_status.missing_sources).</summary>
    public List<string> MissingSources { get; private set; } = [];

    /// <summary>Mensagem para a barra de estado / log da janela.</summary>
    public event Action<string>? Status;
    /// <summary>Pedido de instalacao (o MainForm roda 'asmdbg docs build').</summary>
    public event Func<Task>? InstallRequested;

    public DocsPanel(Func<CallFn?> call)
    {
        _call = call;
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel;
        _queryField = new Field(_query, 0) { BackColor = Theme.Panel };
        _query.PlaceholderText = "Buscar na documentação (diretiva, instrução, macro…)";
        foreach (var b in new[] { _back, _fwd, _home }) b.Width = Theme.S(30);
        _install.Visible = false;
        _results.AddColumn("Resultado", 200, flex: true);
        _results.AddColumn("Doc", 64);
        Controls.AddRange([_back, _fwd, _home, _queryField, _lic, _install, _results, _view]);
        _tip.SetToolTip(_back, "Voltar (Alt+←, botão voltar do mouse)");
        _tip.SetToolTip(_fwd, "Avançar (Alt+→)");
        _tip.SetToolTip(_home, "Início da documentação");
        _tip.SetToolTip(_lic, "Licenças e atribuição das fontes");
        _back.Click += async (_, _) => await Back();
        _fwd.Click += async (_, _) => await Forward();
        _home.Click += async (_, _) => await Navigate(HomePage);
        _lic.Click += async (_, _) => await Navigate("about/licenses");
        _install.Click += async (_, _) => { if (InstallRequested != null) await InstallRequested(); };
        _query.TextChanged += (_, _) => { _debounce.Stop(); _debounce.Start(); };
        _debounce.Tick += async (_, _) => { _debounce.Stop(); await Search(_query.Text); };
        _query.KeyDown += async (_, e) =>
        {
            if (e.KeyCode == Keys.Enter)
            {
                e.SuppressKeyPress = true;
                _debounce.Stop();
                await Search(_query.Text);
                if (_results.Rows.Count > 0) await OpenRow(_results.Rows[0]);
            }
            else if (e.KeyCode == Keys.Down && _results.Rows.Count > 0)
            {
                e.SuppressKeyPress = true;
                _results.Focus();
                _results.SelectedIndex = 0;
            }
        };
        _results.SelectedIndexChanged += async (_, _) =>
        {
            if (!_syncingSelection && _results.SelectedRow is GridRow row) await OpenRow(row);
        };
        _view.LinkClicked += async link => await Navigate(link);
        _view.MouseDown += async (_, e) =>
        {
            if (e.Button == MouseButtons.XButton1) await Back();
            else if (e.Button == MouseButtons.XButton2) await Forward();
        };
        UpdateButtons();
        ShowMessage("Documentação offline", "Digite na busca acima ou aperte F1 numa palavra do editor.");
    }

    /// <summary>Pagina inicial: lista das bibliotecas instaladas.</summary>
    public const string HomePage = "about/index";

    public DocPageView View => _view;
    public NeonGrid Results => _results;
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Query { get => _query.Text; set => _query.Text = value; }
    public bool CanGoBack => _hist > 0;
    public bool CanGoForward => _hist >= 0 && _hist < _history.Count - 1;
    public string CurrentId => _hist >= 0 ? _history[_hist].Id : "";
    public string CurrentAnchor => _hist >= 0 ? _history[_hist].Anchor : "";

    private static int BarH => Theme.S(44);
    private int ResultsW => Math.Clamp(Theme.S(Theme.LayoutValue("docs.results", 380)), Theme.S(160), Math.Max(Theme.S(160), Width / 2));

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_view == null) return;
        int g = Theme.S(6), x = g, y = (BarH - _back.Height) / 2;
        foreach (var b in new Control[] { _back, _fwd, _home }) { b.Location = new Point(x, y); x += b.Width + Theme.S(4); }
        int right = Width - g;
        foreach (var b in new Control[] { _lic, _install }.Where(c => c.Visible)) { right -= b.Width; b.Location = new Point(right, y); right -= Theme.S(6); }
        _queryField.Bounds = new Rectangle(x + Theme.S(4), (BarH - _queryField.Height) / 2, Math.Max(Theme.S(120), right - x - Theme.S(8)), _queryField.Height);
        int top = BarH + 1;
        _results.Bounds = new Rectangle(0, top, ResultsW, Math.Max(0, Height - top));
        _view.Bounds = new Rectangle(ResultsW + 1, top, Math.Max(0, Width - ResultsW - 1), Math.Max(0, Height - top));
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        using var pen = new Pen(Theme.Line);
        g.DrawLine(pen, 0, BarH, Width, BarH);
        g.DrawLine(pen, ResultsW, BarH, ResultsW, Height);
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        if (keyData == (Keys.Alt | Keys.Left)) { _ = Back(); return true; }
        if (keyData == (Keys.Alt | Keys.Right)) { _ = Forward(); return true; }
        if (keyData == (Keys.Control | Keys.L) || keyData == (Keys.Control | Keys.F)) { FocusSearch(); return true; }
        return base.ProcessCmdKey(ref msg, keyData);
    }

    public void FocusSearch()
    {
        _query.Focus();
        _query.SelectAll();
    }

    private void UpdateButtons()
    {
        _back.Enabled = CanGoBack;
        _fwd.Enabled = CanGoForward;
    }

    private void ShowMessage(string title, params string[] lines)
    {
        var blocks = new JsonArray { new JsonObject { ["t"] = "h", ["level"] = 1, ["id"] = "", ["spans"] = new JsonArray { Span(title) } } };
        foreach (var l in lines) blocks.Add(new JsonObject { ["t"] = "p", ["spans"] = new JsonArray { Span(l) } });
        _view.SetPage(new JsonObject { ["id"] = "", ["title"] = title, ["blocks"] = blocks });
    }

    private static JsonObject Span(string x, string f = "") => new() { ["x"] = x, ["f"] = f };

    /// <summary>Confere se o indice existe; sem ele mostra como instalar.</summary>
    public async Task<bool> EnsureInstalled()
    {
        if (_installed == true) return true;
        var call = _call();
        if (call == null) return false;
        var st = await call("docs_status", null) as JsonObject;
        _installed = st?["installed"]?.GetValue<bool>() == true;
        var missing = (st?["missing_sources"] as JsonArray ?? []).Select(m => m?["title"]?.GetValue<string>() ?? "").Where(t => t.Length > 0).ToList();
        MissingSources = missing;
        _install.Visible = !_installed.Value || missing.Count > 0;   // indice antigo sem as fontes novas: oferece atualizar
        _tip.SetToolTip(_install, missing.Count > 0 && _installed.Value
            ? "A documentação instalada não tem: " + string.Join("; ", missing) + ". Clique para baixar e reconstruir o índice."
            : "Baixa a documentação das fontes oficiais (versão e SHA256 fixos)");
        PerformLayout();
        if (!_installed.Value)
        {
            var blocks = new JsonArray
            {
                new JsonObject { ["t"] = "h", ["level"] = 1, ["id"] = "", ["spans"] = new JsonArray { Span("Documentação não instalada") } },
                new JsonObject { ["t"] = "p", ["spans"] = new JsonArray { Span("A documentação é baixada das fontes oficiais (versão e SHA256 fixos) e fica em "), Span(st?["path"]?.GetValue<string>() ?? "", "c"), Span(". Depois disso funciona sem rede.") } },
                new JsonObject { ["t"] = "p", ["spans"] = new JsonArray { Span("Clique em \"Instalar documentação\" acima, ou rode no terminal:") } },
                new JsonObject { ["t"] = "code", ["lang"] = "shell", ["text"] = "asmdbg docs build" },
            };
            _view.SetPage(new JsonObject { ["id"] = "", ["title"] = "", ["blocks"] = blocks });
        }
        return _installed.Value;
    }

    /// <summary>Depois do 'docs build': esquece o estado e reabre a pagina inicial.</summary>
    public async Task Reload()
    {
        _installed = null;
        if (await EnsureInstalled()) await Navigate(HomePage);
    }

    public async Task Search(string text)
    {
        int seq = ++_searchSeq;
        var call = _call();
        if (call == null) return;
        if (string.IsNullOrWhiteSpace(text)) { _results.Clear(); return; }
        if (!await EnsureInstalled()) return;
        var res = await call("docs_search", new { query = text, limit = 60 }) as JsonObject;
        if (seq != _searchSeq) return;   // digitacao mais nova ja pediu outra busca
        var rows = new List<GridRow>();
        foreach (var r in (res?["results"] as JsonArray ?? []).OfType<JsonObject>())
        {
            string id = r["id"]!.GetValue<string>(), anchor = r["anchor"]?.GetValue<string>() ?? "";
            string section = r["section"]?.GetValue<string>() ?? "";
            string title = section.Length > 0 ? section : r["title"]?.GetValue<string>() ?? id;
            rows.Add(new GridRow(title, r["library"]?.GetValue<string>() ?? "") { Tag = (id, anchor) });
        }
        _syncingSelection = true;
        try { _results.SetRows(rows); }
        finally { _syncingSelection = false; }
        Status?.Invoke(rows.Count == 0 ? $"docs: nada encontrado para \"{text}\"" : $"docs: {rows.Count} resultado(s)");
    }

    private Task OpenRow(GridRow row) => row.Tag is (string id, string anchor) ? Navigate(anchor.Length > 0 ? id + "#" + anchor : id) : Task.CompletedTask;

    /// <summary>F1: abre a melhor pagina para a palavra; sem termo exato, busca a palavra.</summary>
    public async Task Lookup(string word, string? library)
    {
        var call = _call();
        if (call == null || !await EnsureInstalled()) return;
        var res = await call("docs_lookup", new { word, library }) as JsonObject;
        var hit = res?["hit"] as JsonObject;
        if (hit == null && word.Length > 1 && word[0] is '.' or '%')
            hit = (await call("docs_lookup", new { word = word[1..], library }) as JsonObject)?["hit"] as JsonObject;
        _query.Text = word;
        _debounce.Stop();
        await Search(word);
        if (hit != null)
        {
            string id = hit["id"]!.GetValue<string>(), anchor = hit["anchor"]?.GetValue<string>() ?? "";
            await Navigate(anchor.Length > 0 ? id + "#" + anchor : id);
        }
        else if (_results.Rows.Count > 0) await OpenRow(_results.Rows[0]);
        else Status?.Invoke($"docs: nada encontrado para \"{word}\"");
    }

    /// <summary>Abre "pagina#ancora", "#ancora" (pagina atual) ou URL externa (navegador do sistema).</summary>
    public async Task Navigate(string target, bool push = true)
    {
        if (target.StartsWith("http://", StringComparison.OrdinalIgnoreCase) || target.StartsWith("https://", StringComparison.OrdinalIgnoreCase))
        {
            try { Process.Start(new ProcessStartInfo(target) { UseShellExecute = true }); }
            catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException) { Status?.Invoke("docs: não consegui abrir " + target); }
            return;
        }
        if (target.Contains("://") || target.StartsWith("news:") || target.StartsWith("mailto:")) return;
        string id = target, anchor = "";
        int hash = target.IndexOf('#');
        if (hash >= 0) { id = target[..hash]; anchor = target[(hash + 1)..]; }
        if (id.Length == 0) id = CurrentId;
        if (id.Length == 0) return;
        if (_hist >= 0) _history[_hist] = (_history[_hist].Id, _history[_hist].Anchor, _view.Scroll);
        if (id == _view.PageId)
        {
            if (anchor.Length == 0 || !_view.ScrollToAnchor(anchor)) _view.Scroll = 0;
        }
        else
        {
            var call = _call();
            if (call == null || !await EnsureInstalled()) return;
            JsonObject? page;
            try { page = await call("docs_page", new { id }) as JsonObject; }
            catch (BackendException ex) { Status?.Invoke("docs: " + ex.Message); return; }
            _view.SetPage(page, anchor);
        }
        if (push)
        {
            if (_hist >= 0 && _history[_hist].Id == id && _history[_hist].Anchor == anchor) { }
            else
            {
                if (_hist < _history.Count - 1) _history.RemoveRange(_hist + 1, _history.Count - _hist - 1);
                _history.Add((id, anchor, _view.Scroll));
                _hist = _history.Count - 1;
            }
        }
        SyncSelection(id, anchor);
        UpdateButtons();
        Status?.Invoke("docs: " + _view.PageTitle);
    }

    private void SyncSelection(string id, string anchor)
    {
        _syncingSelection = true;
        try
        {
            for (int i = 0; i < _results.Rows.Count; i++)
                if (_results.Rows[i].Tag is (string rid, string ra) && rid == id && ra == anchor) { _results.SelectedIndex = i; return; }
        }
        finally { _syncingSelection = false; }
    }

    private async Task Go(int to)
    {
        if (to < 0 || to >= _history.Count) return;
        if (_hist >= 0) _history[_hist] = (_history[_hist].Id, _history[_hist].Anchor, _view.Scroll);
        _hist = to;
        var (id, anchor, scroll) = _history[to];
        if (id != _view.PageId)
        {
            var call = _call();
            if (call == null) return;
            var page = await call("docs_page", new { id }) as JsonObject;
            _view.SetPage(page, null, scroll);
        }
        else _view.Scroll = scroll;
        SyncSelection(id, anchor);
        UpdateButtons();
    }

    public Task Back() => CanGoBack ? Go(_hist - 1) : Task.CompletedTask;
    public Task Forward() => CanGoForward ? Go(_hist + 1) : Task.CompletedTask;

    protected override void Dispose(bool disposing)
    {
        if (disposing) { _debounce.Dispose(); _tip.Dispose(); }
        base.Dispose(disposing);
    }
}
