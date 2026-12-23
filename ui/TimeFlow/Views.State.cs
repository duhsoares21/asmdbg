using System.Drawing.Drawing2D;
using System.Globalization;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Linha do painel ESTADO: a variavel, o texto do valor no cursor e o historico de mudancas dela
/// (para o grafico "no tempo").</summary>
public sealed class StateRow(SymbolInfo variable)
{
    public SymbolInfo Variable { get; } = variable;
    public string Value { get; set; } = "";
    /// <summary>Valor no ponto alinhado de B (modo comparar); hexa cru para comparar com A.</summary>
    public string ValueB { get; set; } = "";
    public string HexA { get; set; } = "";
    public string HexB { get; set; } = "";
    public string InitialHex { get; set; } = "";
    public List<ChangeInfo>? Changes { get; set; }
    public bool Truncated { get; set; }
    public bool ChangedJustBefore { get; set; }
    /// <summary>Alguma pausa achou a variavel escrita fora do codigo do projeto (x86-64).</summary>
    public bool Outside { get; set; }
    /// <summary>O cursor esta no intervalo de uma dessas escritas: o valor mostrado pode ser o antigo.</summary>
    public bool Stale { get; set; }
}

/// <summary>Painel ESTADO: variaveis com o valor no cursor e o grafico ao longo da gravacao; abaixo a ULTIMA
/// ESCRITA da variavel selecionada (exata, do diario de escritas).</summary>
public sealed class StateView : ScrollPainted
{
    private List<StateRow> _rows = [];
    private int _selected = -1;
    private long _base, _now, _cursor;
    private List<(string Text, Color Color, Font Font)> _write = [];
    private Rectangle _goWrite;

    public const string SingleNote = "Divergências aparecem ao comparar duas gravações (ou duas passagens pelo mesmo ponto).";
    public const string NoDivergence = "Nenhuma divergência que possa causar erro entre A e B: valores diferentes só contam quando a análise estática diz que o valor é usado como índice, endereço ou condição sem ser reescrito antes no trecho.";
    public const string GoPoint = "Ir ao ponto";
    public const string GoWriteB = "Última escrita em B";
    public const string GoMovedB = "Escrita em B";

    public static readonly string TruncatedNote = $"trecho longo: alinhados os primeiros {FlowRecording.Count(500000)} pedaços de cada lado; o resto aparece listrado na linha do tempo e nele o fluxo segue normal";

    public static string GoOnly(string side) => $"Trecho que só {side.ToUpperInvariant()} executou";

    private CompareResult? _cmp;
    private bool _showHidden;
    private readonly List<(Rectangle Box, Action Act)> _actions = [];
    private int _paintedHeight;

    public event Action<StateRow?>? SelectionChanged;
    public event Action? GoToWrite;
    /// <summary>Acao num cartao de divergencia: "point", "only", "moved" ou "write".</summary>
    public event Action<DivergenceInfo, string>? DivergenceAction;

    public CompareResult? Compare => _cmp;

    /// <summary>Modo comparar (coluna B, divergencias) ou null para uma gravacao so.</summary>
    public void SetCompare(CompareResult? cmp)
    {
        _cmp = cmp;
        _showHidden = false;
        _paintedHeight = 0;
        Relayout();
    }

    /// <summary>Textos de um cartao de divergencia (o mesmo que a janela pinta; usado pelos testes).</summary>
    public static List<string> DivergenceLines(CompareResult cmp, DivergenceInfo d)
    {
        var lines = new List<string>();
        string uses = FlowRecording.UsesText(d.Uses);
        lines.Add($"Usado {uses} em {d.Function} sem ser reescrito antes no trecho (análise estática).");
        if (d.Moved is MovedInfo m)
            lines.Add($"Por isso a mesma escrita foi para outro lugar: {m.Src} ({m.Text}) escreveu em {m.A.Place} em A e em "
                      + $"{m.B.Place} em B ({FlowRecording.ValueText(m.B.Hex)}).");
        if (d.Only is int o && o < cmp.Only.Count)
        {
            var only = cmp.Only[o];
            string other = only.Side == "a" ? "B" : "A";
            string where = only.File != null ? $"{Path.GetFileName(only.File)}:{only.Line}" + (only.LastLine is int ll && ll > only.Line ? $"–{ll}" : "") : only.Src;
            string writes = only.Writes.Count > 0 ? " Só ali: " + string.Join(", ", only.Writes.Take(4).Select(w => $"{w.Symbol} = {FlowRecording.ValueText(w.Hex)}")) + "." : "";
            lines.Add($"Em {other} o trecho {where} ({only.Function}) não aparece na gravação: só {only.Side.ToUpperInvariant()} o executou.{writes}");
        }
        foreach (var (name, side, stretch) in new[] { ("A", d.A, cmp.A), ("B", d.B, cmp.B) })
        {
            if (side.LastWrite is not WriteInfo w) { lines.Add($"Em {name} o valor vem de antes da gravação (nunca escrito)."); continue; }
            string when = w.Tick < stretch.From ? $"{FlowRecording.Count(stretch.From - w.Tick)} instruções antes do início de {name}" : $"dentro de {name}";
            lines.Add($"Em {name} o valor vem da última escrita, {w.Src} ({w.Text}), {when}.");
        }
        return lines;
    }

    public StateRow? Selected => _selected >= 0 && _selected < _rows.Count ? _rows[_selected] : null;
    /// <summary>Textos do cartao ULTIMA ESCRITA (para os testes).</summary>
    public IReadOnlyList<string> LastWriteLines => _write.Select(l => l.Text).ToList();
    public IReadOnlyList<StateRow> Rows => _rows;
    public int RowH => Theme.S(27);

    public void SetRows(List<StateRow> rows)
    {
        string? keep = Selected?.Variable.Name;
        _rows = rows;
        _paintedHeight = 0;
        _selected = keep == null ? (rows.Count > 0 ? 0 : -1) : rows.FindIndex(r => r.Variable.Name == keep);
        if (_selected < 0 && rows.Count > 0) _selected = 0;
        Relayout();
    }

    public void Select(int index)
    {
        _selected = index;
        Invalidate();
        SelectionChanged?.Invoke(Selected);
    }

    public void SetTime(long baseTick, long now, long cursor)
    {
        _base = baseTick;
        _now = now;
        _cursor = cursor;
        Invalidate();
    }

    /// <summary>Linhas do cartao ULTIMA ESCRITA; canGo = mostra "ir para a escrita".</summary>
    public void SetLastWrite(List<(string Text, Color Color, Font Font)> lines, bool canGo)
    {
        _write = lines;
        _canGo = canGo;
        Relayout();
    }

    private bool _canGo;

    private void Relayout()
    {
        SetContentHeight(Math.Max(_paintedHeight, Theme.S(30) + _rows.Count * RowH + Theme.S(240)));
        Invalidate();
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (_canGo && _goWrite.Contains(e.Location)) { GoToWrite?.Invoke(); return; }
        foreach (var (box, act) in _actions)
            if (box.Contains(e.Location)) { act(); return; }
        int y = e.Y + ScrollY - Theme.S(30);
        if (y < 0) return;
        int i = y / RowH;
        if (i < _rows.Count && i != _selected) Select(i);
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        Cursor = (_canGo && _goWrite.Contains(e.Location)) || _actions.Any(a => a.Box.Contains(e.Location)) ? Cursors.Hand : Cursors.Default;
    }

    private static double? Num(string hex) => FlowRecording.Number(hex) is ulong v ? v : null;

    private void Sparkline(Graphics g, Rectangle r, StateRow row)
    {
        if (row.Changes == null || _now <= _base) return;
        float X(long t) => r.X + (float)((t - _base) / (double)(_now - _base) * r.Width);
        var pts = new List<(long T, double? V)> { (_base, Num(row.InitialHex)) };
        foreach (var c in row.Changes) pts.Add((c.Tick + 1, Num(c.Hex)));
        var nums = pts.Where(p => p.V != null).Select(p => p.V!.Value).ToList();
        using var pen = new Pen(Theme.Acc2, Theme.Sf(1.2));
        if (nums.Count > 0)
        {
            double lo = nums.Min(), hi = nums.Max();
            float Y(double v) => hi == lo ? r.Y + r.Height / 2f : r.Bottom - (float)((v - lo) / (hi - lo) * r.Height);
            for (int i = 0; i < pts.Count; i++)
            {
                if (pts[i].V is not double v) continue;
                float x0 = X(pts[i].T), x1 = i + 1 < pts.Count ? X(pts[i + 1].T) : r.Right;
                g.DrawLine(pen, x0, Y(v), Math.Max(x0, x1), Y(v));
                if (i + 1 < pts.Count && pts[i + 1].V is double w) g.DrawLine(pen, x1, Y(v), x1, Y(w));
            }
        }
        else
            foreach (var c in row.Changes) g.DrawLine(pen, X(c.Tick), r.Y, X(c.Tick), r.Bottom);
        using var cur = new Pen(Theme.Acc, Theme.Sf(1));
        float cx = X(_cursor);
        g.DrawLine(cur, cx, r.Y - Theme.S(2), cx, r.Bottom + Theme.S(2));
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        int w = ContentWidth, pad = Theme.S(10);
        bool cmp = _cmp != null;
        int sparkW = Math.Min(Theme.S(cmp ? 60 : 90), w / 4), valueW = Math.Max(Theme.S(90), w / 3);
        int nameW = w - pad * 2 - sparkW - valueW - Theme.S(12);
        int halfV = valueW / 2;
        int y = -ScrollY + Theme.S(6);
        _actions.Clear();
        Theme.Spaced(g, "VARIÁVEL", Theme.Micro, Theme.Dim, pad, y + Theme.S(4), 0.12);
        if (cmp)
        {
            Theme.Text(g, "A", Theme.Badge, Theme.Acc2, new Rectangle(pad + nameW, y, halfV, Theme.S(20)), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
            Theme.Text(g, "B", Theme.Badge, Theme.Acc, new Rectangle(pad + nameW + halfV, y, valueW - halfV, Theme.S(20)), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
        }
        else
            Theme.Spaced(g, "VALOR", Theme.Micro, Theme.Dim, pad + nameW + valueW - Theme.SpacedWidth("VALOR", Theme.Micro, 0.12), y + Theme.S(4), 0.12);
        Theme.Spaced(g, "NO TEMPO", Theme.Micro, Theme.Dim, w - pad - sparkW, y + Theme.S(4), 0.12);
        y = -ScrollY + Theme.S(30);
        if (_rows.Count == 0)
        {
            Theme.Text(g, "nenhuma variável: use \"+ fixar\"", Theme.UiSmall, Theme.Dim, pad, y + Theme.S(6));
            y += RowH;
        }
        for (int i = 0; i < _rows.Count; i++, y += RowH)
        {
            if (y + RowH < 0 || y > Height) continue;
            var row = _rows[i];
            var rr = new Rectangle(0, y, w, RowH);
            if (i == _selected) using (var b = new SolidBrush(Theme.Sel)) g.FillRectangle(b, rr);
            using (var pen = new Pen(Theme.RowLine)) g.DrawLine(pen, pad, rr.Bottom - 1, w - pad, rr.Bottom - 1);
            Color nameColor = row.Outside ? Theme.Warn : i == _selected ? Theme.Ink : Theme.Lab;
            Theme.Text(g, row.Variable.Name, Theme.Data, nameColor, new Rectangle(pad, y, nameW - Theme.S(18), RowH));
            if (row.Outside)
            {
                int nx = pad + Math.Min(nameW - Theme.S(18), Theme.Measure(row.Variable.Name, Theme.Data).Width);
                Theme.Text(g, "⚠", Theme.Icon, Theme.Warn, new Rectangle(nx, y, Theme.S(18), RowH));
            }
            if (cmp)
            {
                // fora da parte alinhada de A e B (fluxo normal) nao ha valor de B: "—"
                bool differs = row.HexB.Length > 0 && row.HexA != row.HexB;
                bool risky = differs && _cmp!.Divergences.Any(d => d.Symbol == row.Variable.Name);
                Color vc = risky ? Theme.Err : differs ? Theme.Num : Theme.Mut;
                string a = FlowRecording.Number(row.HexA) is ulong va && row.HexA.Length <= 16 ? va.ToString(CultureInfo.InvariantCulture) : row.Value;
                string b = row.HexB.Length == 0 ? "—" : FlowRecording.Number(row.HexB) is ulong vb && row.HexB.Length <= 16 ? vb.ToString(CultureInfo.InvariantCulture) : row.ValueB;
                Theme.Text(g, a, Theme.Data, row.ChangedJustBefore ? Theme.Acc2 : vc,
                    new Rectangle(pad + nameW, y, halfV, RowH), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
                Theme.Text(g, b, Theme.Data, vc,
                    new Rectangle(pad + nameW + halfV, y, valueW - halfV, RowH), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
            }
            else
                Theme.Text(g, row.Value, Theme.Data, row.Stale ? Theme.Warn : row.ChangedJustBefore ? Theme.Acc : Theme.Num,
                    new Rectangle(pad + nameW, y, valueW, RowH), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Sparkline(g, new Rectangle(w - pad - sparkW, y + Theme.S(7), sparkW, RowH - Theme.S(14)), row);
            g.SmoothingMode = SmoothingMode.None;
        }
        y += Theme.S(14);
        Theme.Spaced(g, "ÚLTIMA ESCRITA", Theme.TitleSmall, Theme.Mut, pad, y, 0.14);
        y += Theme.S(22);
        const TextFormatFlags wrap = TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding;
        int textW = Math.Max(Theme.S(40), w - pad * 2 - Theme.S(20));
        int LineH(string text, Font font) =>
            Math.Max(Theme.Measure("A", font).Height, TextRenderer.MeasureText(g, text, font, new Size(textW, 0), wrap).Height);
        int boxH = Theme.S(14) + _write.Sum(l => LineH(l.Text, l.Font) + Theme.S(3)) + (_canGo ? Theme.S(24) : 0);
        var box = new Rectangle(pad, y, w - pad * 2, Math.Max(Theme.S(40), boxH));
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Theme.DrawRound(g, Theme.Line, box, Theme.S(6));
        g.SmoothingMode = SmoothingMode.None;
        int ty = box.Y + Theme.S(7);
        foreach (var (text, color, font) in _write)
        {
            int h = LineH(text, font);
            TextRenderer.DrawText(g, text, font, new Rectangle(box.X + Theme.S(10), ty, textW, h + Theme.S(2)), color, wrap);
            ty += h + Theme.S(3);
        }
        if (_canGo)
        {
            string go = "↦ ir para a escrita";
            var sz = Theme.Measure(go, Theme.UiSmall);
            _goWrite = new Rectangle(box.X + Theme.S(10), ty + Theme.S(3), sz.Width, sz.Height);
            Theme.Text(g, go, Theme.UiSmall, Theme.Acc2, _goWrite.X, _goWrite.Y);
        }
        else _goWrite = Rectangle.Empty;
        y = box.Bottom + Theme.S(10);
        if (_cmp == null)
        {
            TextRenderer.DrawText(g, SingleNote, Theme.UiTiny, new Rectangle(pad, y, w - pad * 2, Theme.S(40)), Theme.Dim,
                TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding);
            y += Theme.S(40);
        }
        else y = PaintDivergences(g, _cmp, pad, y, w - pad * 2);
        // so cresce ate os dados mudarem (SetRows/SetCompare zeram): mudar a altura muda a barra e a largura do
        // texto, e acompanhar para os dois lados repintaria sem fim
        int height = y + ScrollY + Theme.S(20);
        if (height > _paintedHeight)
        {
            _paintedHeight = height;
            BeginInvoke(Relayout);
        }
    }

    private const TextFormatFlags Wrap = TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding;

    private int Paragraph(Graphics g, string text, Font font, Color color, int x, int y, int width)
    {
        var sz = TextRenderer.MeasureText(g, text, font, new Size(width, int.MaxValue), Wrap);
        TextRenderer.DrawText(g, text, font, new Rectangle(x, y, width, sz.Height), color, Wrap);
        return y + sz.Height + Theme.S(4);
    }

    private int Link(Graphics g, string text, int x, int y, Action act)
    {
        var sz = Theme.Measure(text, Theme.UiSmall);
        var r = new Rectangle(x, y, sz.Width + Theme.S(14), sz.Height + Theme.S(6));
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Theme.DrawRound(g, Theme.Alpha(Theme.Acc2, 0.6), r, Theme.S(4));
        g.SmoothingMode = SmoothingMode.None;
        Theme.Text(g, text, Theme.UiSmall, Theme.Acc2, r, TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
        _actions.Add((r, act));
        return r.Right + Theme.S(6);
    }

    private int PaintDivergences(Graphics g, CompareResult cmp, int x, int y, int width)
    {
        int tx = Theme.Spaced(g, "DIVERGÊNCIAS", Theme.TitleSmall, Theme.Mut, x, y, 0.14);
        Theme.Text(g, cmp.Divergences.Count.ToString(CultureInfo.InvariantCulture), Theme.Badge,
            cmp.Divergences.Count > 0 ? Theme.Err : Theme.Dim, tx + Theme.S(8), y);
        y += Theme.S(24);
        if (cmp.Divergences.Count == 0) y = Paragraph(g, NoDivergence, Theme.UiTiny, Theme.Dim, x, y, width);
        foreach (var d in cmp.Divergences)
        {
            int top = y;
            int ix = x + Theme.S(10), iw = width - Theme.S(20);
            y += Theme.S(8);
            int hx = ix;
            Theme.Text(g, "▲", Theme.Icon, Theme.Err, hx, y);
            hx += Theme.S(18);
            var nsz = Theme.Measure(d.Symbol, Theme.DataBold);
            Theme.Text(g, d.Symbol, Theme.DataBold, Theme.Ink, hx, y);
            Theme.Text(g, $"em {d.Function} · {d.Src}", Theme.UiSmall, Theme.Mut, hx + nsz.Width + Theme.S(8), y + Theme.S(1));
            y += Theme.S(24);
            int col = ix + Math.Min(Theme.S(120), iw / 3), colW = (iw - (col - ix)) / 2;
            Theme.Text(g, "A", Theme.Badge, Theme.Acc2, new Rectangle(col, y, colW, Theme.S(18)), TextFormatFlags.Right);
            Theme.Text(g, "B", Theme.Badge, Theme.Acc, new Rectangle(col + colW, y, colW, Theme.S(18)), TextFormatFlags.Right);
            y += Theme.S(18);
            Theme.Text(g, d.Symbol, Theme.Data, Theme.Lab, new Rectangle(ix, y, col - ix, Theme.S(20)));
            Theme.Text(g, FlowRecording.ValueText(d.A.Hex), Theme.Data, Theme.Num, new Rectangle(col, y, colW, Theme.S(20)), TextFormatFlags.Right);
            Theme.Text(g, FlowRecording.ValueText(d.B.Hex), Theme.Data, Theme.Err, new Rectangle(col + colW, y, colW, Theme.S(20)), TextFormatFlags.Right);
            y += Theme.S(24);
            var lines = DivergenceLines(cmp, d);
            int strong = d.Moved != null ? 3 : 2;
            for (int i = 0; i < lines.Count; i++)
                y = Paragraph(g, lines[i], i < strong ? Theme.UiSmall : Theme.UiTiny, i < strong ? Theme.Ink : Theme.Dim, ix, y, iw);
            y += Theme.S(2);
            var div = d;
            var links = new List<(string Text, string Action)> { (GoPoint, "point") };
            if (d.Moved != null) links.Add((GoMovedB, "moved"));
            if (d.Only is int o && o < cmp.Only.Count) links.Add((GoOnly(cmp.Only[o].Side), "only"));
            if (d.B.LastWrite != null) links.Add((GoWriteB, "write"));
            int lx = ix;
            foreach (var (text, action) in links)
            {
                // a linha de botoes quebra quando nao cabe no cartao
                int need = Theme.Measure(text, Theme.UiSmall).Width + Theme.S(14);
                if (lx > ix && lx + need > ix + iw) { lx = ix; y += Theme.S(30); }
                lx = Link(g, text, lx, y, () => DivergenceAction?.Invoke(div, action));
            }
            y += Theme.S(32);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Theme.DrawRound(g, Theme.Alpha(Theme.Err, 0.55), new Rectangle(x, top, width, y - top), Theme.S(6));
            g.SmoothingMode = SmoothingMode.None;
            y += Theme.S(10);
        }
        if (cmp.HiddenCount > 0)
        {
            string names = string.Join(", ", cmp.Hidden.Take(3).Select(h => h.Symbol)) + (cmp.HiddenCount > 3 ? "…" : "");
            string note = $"{cmp.HiddenCount} {(cmp.HiddenCount == 1 ? "diferença sem risco oculta" : "diferenças sem risco ocultas")} ({names}) · {(_showHidden ? "esconder" : "mostrar")}";
            var sz = TextRenderer.MeasureText(g, note, Theme.UiTiny, new Size(width, int.MaxValue), Wrap);
            var r = new Rectangle(x, y, width, sz.Height);
            TextRenderer.DrawText(g, note, Theme.UiTiny, r, Theme.Mut, Wrap);
            _actions.Add((r, () => { _showHidden = !_showHidden; Invalidate(); }));
            y += sz.Height + Theme.S(6);
            if (_showHidden)
                foreach (var h in cmp.Hidden)
                    y = Paragraph(g, $"{h.Symbol}  A {FlowRecording.ValueText(h.HexA)} · B {FlowRecording.ValueText(h.HexB)}  ({h.Function} · {h.Src})",
                        Theme.UiTiny, Theme.Dim, x + Theme.S(10), y, width - Theme.S(10));
        }
        if (cmp.Truncated) y = Paragraph(g, TruncatedNote, Theme.UiTiny, Theme.Err, x, y, width);
        return y;
    }
}

/// <summary>LINHA DO TEMPO: regua em instrucoes, os frames (passagens pelo marcador), as mudancas da
/// variavel selecionada e o cursor. Clique ou arraste para mover.</summary>
public sealed class TimelineView : NeonControl
{
    private long _base, _now, _cursor;
    private List<long> _frames = [];
    private List<(long Tick, string Text)> _events = [];
    private bool _drag;
    private Stretch? _a, _b;
    private long _cursorB;
    private List<long> _divergences = [];
    private List<MarkInfo> _marks = [];
    private List<Stretch> _passes = [];
    private long _alignedA, _alignedB;

    public event Action<long>? Seek;

    public const string Hint = "gravação completa · clique ou arraste para mover";
    public const string CompareHint = "A × B na gravação inteira · dentro de A e B o fluxo alinhado; fora, o normal";

    /// <summary>Passagens pela funcao de alinhamento (ou trechos entre marcas) e ate onde A e B foram alinhados.</summary>
    public void SetPasses(List<Stretch> passes, long alignedToA, long alignedToB)
    {
        _passes = passes;
        _alignedA = alignedToA;
        _alignedB = alignedToB;
        Invalidate();
    }

    public IReadOnlyList<Stretch> Passes => _passes;

    /// <summary>Modo comparar: os dois trechos, o ponto alinhado de B (-1 = cursor fora de A e B) e as divergencias
    /// (ticks de A); a = null desliga.</summary>
    public void SetCompare(Stretch? a, Stretch? b, long cursorB, List<long> divergences)
    {
        _a = a;
        _b = b;
        _cursorB = cursorB;
        _divergences = divergences;
        Invalidate();
    }

    public void SetMarks(List<MarkInfo> marks) { _marks = marks; Invalidate(); }

    public void SetRange(long baseTick, long now, List<long> frames)
    {
        _base = baseTick;
        _now = now;
        _frames = frames;
        Invalidate();
    }

    public void SetCursor(long tick) { _cursor = tick; Invalidate(); }

    public void SetEvents(List<(long Tick, string Text)> events) { _events = events; Invalidate(); }

    private int TrackLeft => Theme.S(44);
    private int TrackRight => Width - Theme.S(16);

    public float XOf(long tick) => _now <= _base ? TrackLeft : TrackLeft + (float)((tick - _base) / (double)(_now - _base) * (TrackRight - TrackLeft));

    public long TickAt(int x) => _now <= _base ? _base : _base + (long)Math.Round(Math.Clamp((x - TrackLeft) / (double)(TrackRight - TrackLeft), 0, 1) * (_now - _base));

    protected override void OnMouseDown(MouseEventArgs e)
    {
        base.OnMouseDown(e);
        if (e.Button != MouseButtons.Left) return;
        _drag = true;
        Capture = true;
        Seek?.Invoke(TickAt(e.X));
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        if (_drag) Seek?.Invoke(TickAt(e.X));
    }

    protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); _drag = false; Capture = false; }

    /// <summary>Passo da regua: 1, 2 ou 5 vezes uma potencia de 10, com uns 8 rotulos.</summary>
    public static long RulerStep(long span)
    {
        double raw = Math.Max(1, span / 8.0);
        double p = Math.Pow(10, Math.Floor(Math.Log10(raw)));
        foreach (double m in new[] { 1.0, 2, 5, 10 }) if (m * p >= raw) return Math.Max(1, (long)(m * p));
        return (long)(10 * p);
    }

    public static string TickText(long n) => n switch
    {
        >= 1_000_000 => (n / 1_000_000.0).ToString("0.##", CultureInfo.GetCultureInfo("pt-BR")) + " mi",
        >= 10_000 => (n / 1000.0).ToString("0.#", CultureInfo.GetCultureInfo("pt-BR")) + " mil",
        _ => n.ToString(CultureInfo.InvariantCulture),
    };

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        int rulerY = Theme.S(8), trackY = Theme.S(30), trackH = Math.Max(Theme.S(40), Height - trackY - Theme.S(10));
        using var linePen = new Pen(Theme.Line);
        // regua (instrucoes desde o inicio da gravacao)
        long span = Math.Max(1, _now - _base), step = RulerStep(span);
        for (long t = 0; t <= span; t += step)
        {
            float x = XOf(_base + t);
            g.DrawLine(linePen, x, rulerY + Theme.S(12), x, rulerY + Theme.S(18));
            string label = TickText(t);
            var sz = Theme.Measure(label, Theme.Micro);
            Theme.Text(g, label, Theme.Micro, Theme.Dim, (int)Math.Min(x - sz.Width / 2f, TrackRight - sz.Width), rulerY);
        }
        Theme.Text(g, "instr.", Theme.Micro, Theme.Dim, Theme.S(4), rulerY);
        // trilha
        var track = new Rectangle(TrackLeft, trackY, TrackRight - TrackLeft, trackH);
        using (var b = new SolidBrush(Theme.Mix(Theme.Panel, Theme.Panel2, 0.9f))) g.FillRectangle(b, track);
        if (_a != null && _b != null)
        {
            // as passagens pela funcao de alinhamento: um traco e o numero em cada inicio
            foreach (var (p, i) in _passes.Select((p, i) => (p, i)))
            {
                float px = XOf(p.From);
                using (var pp = new Pen(Theme.Alpha(Theme.Mut, 0.6)) { DashStyle = DashStyle.Dot }) g.DrawLine(pp, px, track.Y, px, track.Bottom);
                // no alto, depois da letra A/B do trecho que comeca ali (embaixo ficam as divergencias)
                if (_passes.Count <= 40) Theme.Text(g, $"{i + 1}ª", Theme.Micro, Theme.Mut, (int)px + Theme.S(20), track.Y + Theme.S(3));
            }
            foreach (var (s, c, name, aligned) in new[] { (_a, Theme.Acc2, "A", _alignedA), (_b, Theme.Acc, "B", _alignedB) })
            {
                long end = aligned > s.From && aligned < s.To ? aligned : s.To;
                float x0 = XOf(s.From), x1 = Math.Max(x0 + 2, XOf(end)), x2 = Math.Max(x1, XOf(s.To));
                using (var b = new SolidBrush(Theme.Alpha(c, 0.16))) g.FillRectangle(b, x0, track.Y, x1 - x0, track.Height);
                using (var b = new SolidBrush(c)) g.FillRectangle(b, x0, track.Bottom - Theme.S(3), x1 - x0, Theme.S(3));
                if (x2 > x1)    // depois da parte alinhada (trecho cortado): listrado, fluxo normal
                    using (var hb = new HatchBrush(HatchStyle.WideUpwardDiagonal, Theme.Alpha(c, 0.22), Color.Transparent))
                        g.FillRectangle(hb, x1, track.Y, x2 - x1, track.Height);
                Theme.Text(g, name, Theme.Badge, c, (int)x0 + Theme.S(4), track.Y + Theme.S(2));
            }
        }
        // frames: um traco por passagem pelo marcador (densidade quando ha mais frames que pixels)
        if (_frames.Count > 0)
        {
            using var fp = new Pen(Theme.Alpha(Theme.Acc2, _frames.Count > track.Width ? 0.25 : 0.55));
            int fy = track.Bottom - Theme.S(10);
            float lastX = -1;
            foreach (long f in _frames)
            {
                float x = XOf(f);
                if (x - lastX < 1) continue;
                lastX = x;
                g.DrawLine(fp, x, fy, x, track.Bottom - Theme.S(2));
            }
        }
        // mudancas da variavel selecionada
        g.SmoothingMode = SmoothingMode.AntiAlias;
        int ey = track.Y + Theme.S(16);
        for (int i = 0; i < _events.Count; i++)
        {
            float x = XOf(_events[i].Tick);
            Diamond(g, x, ey, Theme.S(5), Theme.Acc2);
            // rotulo so quando cabe antes do proximo losango
            float next = i + 1 < _events.Count ? XOf(_events[i + 1].Tick) : TrackRight;
            var sz = Theme.Measure(_events[i].Text, Theme.Micro);
            if (x + Theme.S(10) + sz.Width < next - Theme.S(6))
                Theme.Text(g, _events[i].Text, Theme.Micro, Theme.Acc2, (int)x + Theme.S(8), ey - sz.Height / 2);
        }
        // marcas e divergencias
        foreach (var m in _marks)
        {
            float x = XOf(m.Tick);
            using (var mp = new Pen(Theme.Num)) g.DrawLine(mp, x, track.Y, x, track.Bottom);
            Theme.Text(g, "⚑" + (m.Label.Length > 0 ? " " + m.Label : ""), Theme.Micro, Theme.Num, (int)x + Theme.S(2), track.Bottom - Theme.S(28));
        }
        foreach (long d in _divergences)
        {
            float x = XOf(d);
            Diamond(g, x, track.Bottom - Theme.S(12), Theme.S(5), Theme.Err);
        }
        if (_a != null && _b != null && _cursorB >= 0)
        {
            float bx = XOf(_cursorB);
            using (var bp = new Pen(Theme.Alpha(Theme.Acc, 0.8), Theme.Sf(2)) { DashStyle = DashStyle.Dash }) g.DrawLine(bp, bx, rulerY + Theme.S(16), bx, track.Bottom);
        }
        // cursor
        float cx = XOf(_cursor);
        Color cc = _a != null ? Theme.Acc2 : Theme.Acc;
        using (var cp = new Pen(cc, Theme.Sf(2))) g.DrawLine(cp, cx, rulerY + Theme.S(16), cx, track.Bottom);
        Diamond(g, cx, trackY + Theme.S(4), Theme.S(6), cc);
        g.SmoothingMode = SmoothingMode.None;
        string text = _a != null ? CompareHint : Hint;
        var hint = Theme.Measure(text, Theme.Micro);
        Theme.Text(g, text, Theme.Micro, Theme.Dim, TrackRight - hint.Width - Theme.S(6), track.Bottom - hint.Height - Theme.S(14));
    }

    private static void Diamond(Graphics g, float x, float y, float r, Color c)
    {
        using var b = new SolidBrush(c);
        g.FillPolygon(b, new PointF[] { new(x, y - r), new(x + r, y), new(x, y + r), new(x - r, y) });
    }
}
