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
    public string InitialHex { get; set; } = "";
    public List<ChangeInfo>? Changes { get; set; }
    public bool Truncated { get; set; }
    public bool ChangedJustBefore { get; set; }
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

    public event Action<StateRow?>? SelectionChanged;
    public event Action? GoToWrite;

    public StateRow? Selected => _selected >= 0 && _selected < _rows.Count ? _rows[_selected] : null;
    public IReadOnlyList<StateRow> Rows => _rows;
    public int RowH => Theme.S(27);

    public void SetRows(List<StateRow> rows)
    {
        string? keep = Selected?.Variable.Name;
        _rows = rows;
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
        SetContentHeight(Theme.S(30) + _rows.Count * RowH + Theme.S(240));
        Invalidate();
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (_canGo && _goWrite.Contains(e.Location)) { GoToWrite?.Invoke(); return; }
        int y = e.Y + ScrollY - Theme.S(30);
        if (y < 0) return;
        int i = y / RowH;
        if (i < _rows.Count && i != _selected) Select(i);
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        Cursor = _canGo && _goWrite.Contains(e.Location) ? Cursors.Hand : Cursors.Default;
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
        int sparkW = Math.Min(Theme.S(90), w / 4), valueW = Math.Max(Theme.S(90), w / 3);
        int nameW = w - pad * 2 - sparkW - valueW - Theme.S(12);
        int y = -ScrollY + Theme.S(6);
        Theme.Spaced(g, "VARIÁVEL", Theme.Micro, Theme.Dim, pad, y + Theme.S(4), 0.12);
        Theme.Text(g, "A", Theme.Badge, Theme.Acc2, new Rectangle(pad + nameW, y, valueW, Theme.S(20)), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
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
            Theme.Text(g, row.Variable.Name, Theme.Data, i == _selected ? Theme.Ink : Theme.Lab, new Rectangle(pad, y, nameW, RowH));
            Theme.Text(g, row.Value, Theme.Data, row.ChangedJustBefore ? Theme.Acc : Theme.Num,
                new Rectangle(pad + nameW, y, valueW, RowH), TextFormatFlags.Right | TextFormatFlags.VerticalCenter);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Sparkline(g, new Rectangle(w - pad - sparkW, y + Theme.S(7), sparkW, RowH - Theme.S(14)), row);
            g.SmoothingMode = SmoothingMode.None;
        }
        y += Theme.S(14);
        Theme.Spaced(g, "ÚLTIMA ESCRITA", Theme.TitleSmall, Theme.Mut, pad, y, 0.14);
        y += Theme.S(22);
        int boxH = Theme.S(14) + _write.Sum(l => Theme.Measure("A", l.Font).Height + Theme.S(3)) + (_canGo ? Theme.S(24) : 0);
        var box = new Rectangle(pad, y, w - pad * 2, Math.Max(Theme.S(40), boxH));
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Theme.DrawRound(g, Theme.Line, box, Theme.S(6));
        g.SmoothingMode = SmoothingMode.None;
        int ty = box.Y + Theme.S(7);
        foreach (var (text, color, font) in _write)
        {
            int h = Theme.Measure("A", font).Height;
            Theme.Text(g, text, font, color, new Rectangle(box.X + Theme.S(10), ty, box.Width - Theme.S(20), h + Theme.S(2)));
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
        TextRenderer.DrawText(g, SingleNote, Theme.UiTiny, new Rectangle(pad, y, w - pad * 2, Theme.S(40)), Theme.Dim,
            TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding);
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

    public event Action<long>? Seek;

    public const string Hint = "uma gravação · clique ou arraste para mover";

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
        Theme.Text(g, "A", Theme.TitleBig, Theme.Acc2, Theme.S(14), trackY + trackH / 2 - Theme.S(10));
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
        // cursor
        float cx = XOf(_cursor);
        using (var cp = new Pen(Theme.Acc, Theme.Sf(2))) g.DrawLine(cp, cx, rulerY + Theme.S(16), cx, track.Bottom);
        Diamond(g, cx, trackY + Theme.S(4), Theme.S(6), Theme.Acc);
        g.SmoothingMode = SmoothingMode.None;
        var hint = Theme.Measure(Hint, Theme.Micro);
        Theme.Text(g, Hint, Theme.Micro, Theme.Dim, TrackRight - hint.Width - Theme.S(6), track.Bottom - hint.Height - Theme.S(14));
    }

    private static void Diamond(Graphics g, float x, float y, float r, Color c)
    {
        using var b = new SolidBrush(c);
        g.FillPolygon(b, new PointF[] { new(x, y - r), new(x + r, y), new(x, y + r), new(x - r, y) });
    }
}
