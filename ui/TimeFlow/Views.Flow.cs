using System.Drawing.Drawing2D;
using System.Globalization;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Painel FLUXO: os trechos em volta do cursor em raias por funcao (na ordem em que aparecem), um
/// no por trecho, ligados na ordem em que rodaram; o atual destacado. Clique num no = ir para aquele trecho.</summary>
public sealed class FlowLanes : NeonControl
{
    private const int MaxLanes = 11;
    private static readonly Color[] LaneColors = [Theme.Lab, Theme.Str, Theme.Acc2, Theme.Num, Theme.Mut, Theme.Acc];
    private List<RunInfo> _runs = [];
    private int? _current;
    private readonly List<string> _lanes = [];
    private readonly List<(Rectangle Box, RunInfo Run)> _hits = [];
    private float? _anchorX, _clickedX;

    public event Action<RunInfo>? RunClicked;

    /// <summary>Os nos pintados (caixa e trecho), para clicar nos testes.</summary>
    public IReadOnlyList<(Rectangle Box, RunInfo Run)> Nodes => _hits;
    /// <summary>A caixa do no atual na ultima pintura (vazia sem trecho atual).</summary>
    public Rectangle CurrentBox { get; private set; }

    public FlowLanes() { Cursor = Cursors.Default; }

    public IReadOnlyList<string> Lanes => _lanes;

    public static string LaneOf(RunInfo r) => r.Function.Length > 0 ? r.Function : "(sem rótulo)";

    public void SetRuns(List<RunInfo> runs, int? current)
    {
        // depois de um clique o no clicado vira o atual no mesmo lugar (o resto anda em volta): recentrar levaria um laco
        // repetido de volta ao mesmo desenho e o clique pareceria nao fazer nada
        _anchorX = _clickedX;
        _clickedX = null;
        _runs = runs;
        _current = current;
        _lanes.Clear();
        foreach (var r in runs)
        {
            string lane = LaneOf(r);
            if (!_lanes.Contains(lane) && _lanes.Count < MaxLanes) _lanes.Add(lane);
        }
        if (runs.Any(r => !_lanes.Contains(LaneOf(r)))) _lanes.Add("(outras)");
        Invalidate();
    }

    private int LaneIndex(RunInfo r)
    {
        int i = _lanes.IndexOf(LaneOf(r));
        return i >= 0 ? i : _lanes.Count - 1;
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (e.Button != MouseButtons.Left || HitAt(e.Location) is not var (box, run)) return;
        _clickedX = box.X + box.Width / 2f;
        RunClicked?.Invoke(run);
    }

    /// <summary>O no sob o ponto: com nos juntos as margens de clique se sobrepoem, entao vale o de centro mais proximo
    /// (pegar o primeiro da lista levava ao no anterior ao clicado).</summary>
    public (Rectangle Box, RunInfo Run)? HitAt(Point p)
    {
        (Rectangle, RunInfo)? best = null;
        double bestD = double.MaxValue;
        foreach (var (box, run) in _hits)
        {
            if (!Rectangle.Inflate(box, Theme.S(4), Theme.S(4)).Contains(p)) continue;
            double dx = p.X - (box.X + box.Width / 2.0), dy = p.Y - (box.Y + box.Height / 2.0), d = dx * dx + dy * dy;
            if (d < bestD) { bestD = d; best = (box, run); }
        }
        return best;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        bool on = HitAt(e.Location) != null;
        Cursor = on ? Cursors.Hand : Cursors.Default;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        _hits.Clear();
        if (_runs.Count == 0)
        {
            Theme.Text(g, "nenhum trecho neste ponto", Theme.UiSmall, Theme.Dim, Theme.S(12), Theme.S(12));
            return;
        }
        int labelW = Theme.S(118), laneH = Theme.S(22), top = Theme.S(6);
        int captionH = Theme.S(24);
        int avail = Height - top - captionH;
        if (_lanes.Count * laneH > avail) laneH = Math.Max(Theme.S(12), avail / Math.Max(1, _lanes.Count));
        for (int i = 0; i < _lanes.Count; i++)
        {
            var row = new Rectangle(0, top + i * laneH, Width, laneH);
            if (i % 2 == 1) using (var b = new SolidBrush(Theme.Mix(Theme.Panel, Theme.Panel2, 0.7f))) g.FillRectangle(b, row);
            bool cur = _current is int c && c < _runs.Count && LaneIndex(_runs[c]) == i;
            Color fc = cur ? Theme.Num : _lanes[i].StartsWith('(') ? Theme.Dim : Theme.Mut;
            Theme.Text(g, _lanes[i], cur ? Theme.DataBold : Theme.Data, fc, new Rectangle(Theme.S(8), row.Y, labelW - Theme.S(12), laneH));
        }
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, labelW, top, labelW, top + _lanes.Count * laneH);
        int left = labelW + Theme.S(16), right = Width - Theme.S(14);
        int cur0 = _current ?? _runs.Count - 1;
        float step = Math.Clamp((right - left) / (float)Math.Max(1, _runs.Count), Theme.Sf(8), Theme.Sf(26));
        // cabe tudo: da esquerda; senao o atual no centro, sem deixar sobra nas pontas
        float total = (_runs.Count - 1) * step, width = right - left;
        float origin = total <= width ? left : Math.Clamp(left + width / 2f - cur0 * step, right - total, left);
        // depois de um clique: o no clicado (agora o atual) fica sob o mouse, mesmo que sobre espaco numa ponta
        if (_anchorX is float ax && _current is int ac) origin = ax - ac * step;
        float X(int i) => origin + i * step;
        float Y(int i) => top + LaneIndex(_runs[i]) * laneH + laneH / 2f;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        using (var pen = new Pen(Theme.Alpha(Theme.Acc2, 0.55), Theme.Sf(1.4)))
            for (int i = 1; i < _runs.Count; i++)
            {
                float x0 = X(i - 1), x1 = X(i);
                if (x1 < left || x0 > right) continue;
                g.DrawLine(pen, Math.Max(left, x0), Y(i - 1), Math.Min(right, x1), Y(i));
            }
        float node = Math.Min(Theme.Sf(11), Math.Max(Theme.Sf(6), laneH * 0.55f));
        CurrentBox = Rectangle.Empty;
        for (int i = 0; i < _runs.Count; i++)
        {
            float x = X(i);
            if (x < left - node || x > right + node) continue;
            bool isCur = i == _current;
            float sz = isCur ? node + Theme.Sf(5) : node;
            var box = new RectangleF(x - sz / 2, Y(i) - sz / 2, sz, sz);
            Color lc = LaneColors[LaneIndex(_runs[i]) % LaneColors.Length];
            Theme.FillRound(g, isCur ? Theme.Rgb(0xffe3f3) : lc, box, Theme.S(3));
            if (isCur)
            {
                Theme.Glow(g, Theme.Acc, box, Theme.S(3), Theme.S(5), 0.6);
                Theme.DrawRound(g, Theme.Acc, box, Theme.S(3), Theme.Sf(2));
            }
            _hits.Add((Rectangle.Round(box), _runs[i]));
            if (isCur) CurrentBox = Rectangle.Round(box);
        }
        g.SmoothingMode = SmoothingMode.None;
        if (_current is int k && k < _runs.Count)
        {
            var r = _runs[k];
            string cap = (r.Label.Length > 0 ? (r.Label == r.Function ? r.Label : r.Function + " / " + AtInfo.ShortLabel(r.Function, r.Label)) : LaneOf(r)) + (r.Src.Length > 0 ? " · " + r.Src : "") + $" · {r.Count} instr.";
            Theme.Text(g, cap, Theme.DataBold, Theme.Ink, new Rectangle(left, Height - captionH, right - left, captionH), TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
        }
    }
}

/// <summary>Painel CODIGO: o fonte gravado (copia do arquivo .tflow) com o numero de passagens de cada linha,
/// o trecho atual em faixa e a linha atual com ▶. Clique numa linha = proxima passagem por ela.</summary>
public sealed class PassCode : ScrollPainted
{
    private string[] _lines = [];
    private Dictionary<int, long> _hits = [];
    private Dictionary<int, long>? _hitsB;
    private int _current, _bandFrom, _bandTo, _frameLine;

    public string File { get; private set; } = "";
    public event Action<int>? LineClicked;
    public event Action<int, Point>? LineMenu;

    public int LineH => Theme.S(19);
    public int TopLine => ScrollY / LineH + 1;
    public int CurrentLine => _current;

    /// <summary>Passagens de A e de B por linha (modo comparar); hitsB null = uma gravacao so.</summary>
    public void SetSource(string file, string text, Dictionary<int, long> hits, Dictionary<int, long>? hitsB)
    {
        _hitsB = hitsB;
        Load(file, text, hits);
    }

    public bool IsCompare => _hitsB != null;
    public long HitsB(int line) => _hitsB != null && _hitsB.TryGetValue(line, out long n) ? n : 0;
    public long HitsA(int line) => _hits.TryGetValue(line, out long n) ? n : 0;

    public void SetSource(string file, string text, Dictionary<int, long> hits)
    {
        _hitsB = null;
        Load(file, text, hits);
    }

    private void Load(string file, string text, Dictionary<int, long> hits)
    {
        File = file;
        _lines = text.Replace("\r\n", "\n").Split('\n');
        if (_lines.Length > 0 && _lines[^1].Length == 0) _lines = _lines[..^1];
        _hits = hits;
        SetContentHeight(_lines.Length * LineH + Theme.S(8));
        Invalidate();
    }

    /// <summary>Linha atual (0 = nenhuma), faixa do trecho atual e a linha do marcador de frame neste arquivo.</summary>
    public void SetCurrent(int line, int bandFrom, int bandTo, int frameLine)
    {
        _current = line;
        _bandFrom = bandFrom;
        _bandTo = bandTo;
        _frameLine = frameLine;
        if (line > 0)
        {
            int y = (line - 1) * LineH;
            if (y < ScrollY + LineH * 2 || y > ScrollY + Height - LineH * 4)
                VBar.Value = Math.Max(0, y - Height / 3);
        }
        Invalidate();
    }

    protected override void OnResize(EventArgs e)
    {
        base.OnResize(e);
        SetContentHeight(_lines.Length * LineH + Theme.S(8));
    }

    private int LineAt(int y) => (y + ScrollY - Theme.S(4)) / LineH + 1;

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        int line = LineAt(e.Y);
        if (line < 1 || line > _lines.Length) return;
        if (e.Button == MouseButtons.Right) LineMenu?.Invoke(line, e.Location);
        else if (e.Button == MouseButtons.Left) LineClicked?.Invoke(line);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        if (_lines.Length == 0)
        {
            Theme.Text(g, "sem fonte gravado para este ponto", Theme.UiSmall, Theme.Dim, Theme.S(12), Theme.S(12));
            return;
        }
        int numW = Theme.S(46), passW = Theme.S(_hitsB != null ? 84 : 54), codeX = numW + passW + Theme.S(18);
        int first = Math.Max(1, LineAt(0)), last = Math.Min(_lines.Length, LineAt(Height) + 1);
        float charW = Theme.Measure("MMMMMMMMMM", Theme.Code).Width / 10f;
        for (int line = first; line <= last; line++)
        {
            int y = Theme.S(4) + (line - 1) * LineH - ScrollY;
            var row = new Rectangle(0, y, ContentWidth, LineH);
            long hitA = HitsA(line), hitB = HitsB(line);
            bool onlyOne = _hitsB != null && (hitA > 0) != (hitB > 0);
            if (onlyOne)
                using (var b = new SolidBrush(Theme.Alpha(Theme.Err, 0.10))) g.FillRectangle(b, row);
            if (line >= _bandFrom && line <= _bandTo && _bandFrom > 0)
                using (var b = new SolidBrush(Theme.Alpha(Theme.Acc, 0.13))) g.FillRectangle(b, row);
            if (line == _current)
            {
                using (var b = new SolidBrush(Theme.Cur)) g.FillRectangle(b, row);
                using var pen = new Pen(Theme.Acc);
                g.DrawLine(pen, 0, y, 0, y + LineH - 1);
            }
            Theme.Text(g, line.ToString(CultureInfo.InvariantCulture), Theme.Micro, line == _current ? Theme.Ink : Theme.Dim,
                new Rectangle(0, y, numW - Theme.S(4), LineH), TextFormatFlags.VerticalCenter | TextFormatFlags.Right);
            if (_hitsB != null)
            {
                int half = (passW - Theme.S(4)) / 2;
                if (hitA > 0 || hitB > 0)
                {
                    Theme.Text(g, hitA > 0 ? FlowRecording.Count(hitA) : "0", Theme.Micro, hitA > 0 ? Theme.Acc2 : Theme.Err,
                        new Rectangle(numW, y, half, LineH), TextFormatFlags.VerticalCenter | TextFormatFlags.Right);
                    Theme.Text(g, hitB > 0 ? FlowRecording.Count(hitB) : "0", Theme.Micro, hitB > 0 ? Theme.Acc : Theme.Err,
                        new Rectangle(numW + half, y, half, LineH), TextFormatFlags.VerticalCenter | TextFormatFlags.Right);
                }
            }
            else if (_hits.TryGetValue(line, out long n))
                Theme.Text(g, n.ToString("N0", CultureInfo.GetCultureInfo("pt-BR")), Theme.Micro, Theme.Acc2,
                    new Rectangle(numW, y, passW - Theme.S(4), LineH), TextFormatFlags.VerticalCenter | TextFormatFlags.Right);
            if (line == _frameLine) Theme.Text(g, "⧗", Theme.Icon, Theme.Num, numW + passW, y + Theme.S(1));
            if (line == _current) Theme.Text(g, "▶", Theme.Icon, Theme.Acc, numW + passW + Theme.S(2), y + Theme.S(1));
            string text = CodeView.ExpandTabs(_lines[line - 1]);
            bool ran = _hits.ContainsKey(line) || HitsB(line) > 0;
            foreach (var (index, token, c, style) in CodeView.Colorize(text, true))
            {
                Font f = style switch { 1 => Theme.CodeItalic, 2 => Theme.CodeSemi, 3 => Theme.CodeBold, _ => Theme.Code };
                int x = codeX + (int)Math.Round(charW * index);
                if (x > ContentWidth) break;
                TextRenderer.DrawText(g, token, f, new Point(x, y + Theme.S(1)), ran || _hits.Count == 0 ? c : Theme.Mix(c, Theme.Panel, 0.35f), Theme.TextFlags);
            }
        }
    }
}
