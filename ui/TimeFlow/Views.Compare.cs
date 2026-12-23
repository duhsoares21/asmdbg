using System.Drawing.Drawing2D;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Painel FLUXO no modo comparar: as colunas do alinhamento A × B em volta do cursor, em raias por
/// funcao; em cada raia A em cima (ciano) e B embaixo (magenta); colunas que so um lado executou ganham a faixa
/// vermelha "só um executou". Clique num no = ir para aquele bloco naquele lado.</summary>
public sealed class CompareLanes : NeonControl
{
    private const int MaxLanes = 11;
    private List<CompareColumn> _columns = [];
    private int? _current;
    private char _side = 'a';
    private readonly List<string> _lanes = [];
    private readonly List<(Rectangle Box, char Side, StepInfo Step)> _hits = [];
    private float? _anchorX, _clickedX;

    public event Action<char, long>? ColumnClicked;

    /// <summary>Os nos pintados (caixa, lado e bloco), para clicar nos testes.</summary>
    public IReadOnlyList<(Rectangle Box, char Side, StepInfo Step)> Nodes => _hits;

    public IReadOnlyList<CompareColumn> Columns => _columns;
    public IReadOnlyList<string> Lanes => _lanes;
    public int OneSided => _columns.Count(c => (c.A == null) != (c.B == null));

    private static string LaneOf(StepInfo s) => s.Function.Length > 0 ? s.Function : "(sem rótulo)";

    public void SetColumns(List<CompareColumn> columns, int? current, char side)
    {
        _anchorX = _clickedX;       // o no clicado fica onde estava (ver FlowLanes.SetRuns)
        _clickedX = null;
        _columns = columns;
        _current = current;
        _side = side;
        _lanes.Clear();
        foreach (var c in columns)
            foreach (var s in new[] { c.A, c.B })
                if (s != null && !_lanes.Contains(LaneOf(s)) && _lanes.Count < MaxLanes) _lanes.Add(LaneOf(s));
        if (columns.Any(c => (c.A != null && !_lanes.Contains(LaneOf(c.A))) || (c.B != null && !_lanes.Contains(LaneOf(c.B)))))
            _lanes.Add("(outras)");
        Invalidate();
    }

    private int LaneIndex(StepInfo s)
    {
        int i = _lanes.IndexOf(LaneOf(s));
        return i >= 0 ? i : _lanes.Count - 1;
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (e.Button != MouseButtons.Left || HitAt(e.Location) is not var (box, side, step)) return;
        _clickedX = box.X - Theme.S(2);
        ColumnClicked?.Invoke(side, step.Tick);
    }

    /// <summary>O no sob o ponto, o de centro mais proximo (as margens de clique de nos juntos se sobrepoem).</summary>
    public (Rectangle Box, char Side, StepInfo Step)? HitAt(Point p)
    {
        (Rectangle, char, StepInfo)? best = null;
        double bestD = double.MaxValue;
        foreach (var (box, side, step) in _hits)
        {
            if (!Rectangle.Inflate(box, Theme.S(3), Theme.S(3)).Contains(p)) continue;
            double dx = p.X - (box.X + box.Width / 2.0), dy = p.Y - (box.Y + box.Height / 2.0), d = dx * dx + dy * dy;
            if (d < bestD) { bestD = d; best = (box, side, step); }
        }
        return best;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        Cursor = HitAt(e.Location) != null ? Cursors.Hand : Cursors.Default;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        _hits.Clear();
        if (_columns.Count == 0)
        {
            Theme.Text(g, "nenhum bloco do projeto neste ponto", Theme.UiSmall, Theme.Dim, Theme.S(12), Theme.S(12));
            return;
        }
        int labelW = Theme.S(118), laneH = Theme.S(26), top = Theme.S(6), captionH = Theme.S(24);
        int avail = Height - top - captionH - Theme.S(6);
        if (_lanes.Count * laneH > avail) laneH = Math.Max(Theme.S(14), avail / Math.Max(1, _lanes.Count));
        int lanesBottom = top + _lanes.Count * laneH;
        for (int i = 0; i < _lanes.Count; i++)
        {
            var row = new Rectangle(0, top + i * laneH, Width, laneH);
            if (i % 2 == 1) using (var b = new SolidBrush(Theme.Mix(Theme.Panel, Theme.Panel2, 0.7f))) g.FillRectangle(b, row);
            Theme.Text(g, _lanes[i], Theme.Data, _lanes[i].StartsWith('(') ? Theme.Dim : Theme.Mut, new Rectangle(Theme.S(8), row.Y, labelW - Theme.S(12), laneH));
        }
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, labelW, top, labelW, lanesBottom);
        int left = labelW + Theme.S(12), right = Width - Theme.S(12);
        int cur0 = _current ?? 0;
        float step = Math.Clamp((right - left) / (float)Math.Max(1, _columns.Count), Theme.Sf(10), Theme.Sf(30));
        float total = _columns.Count * step, width = right - left;
        float origin = total <= width ? left : Math.Clamp(left + width / 2f - (cur0 + 0.5f) * step, right - total, left);
        if (_anchorX is float ax && _current is int ac) origin = ax - ac * step;   // o no clicado fica sob o mouse
        float X(int i) => origin + i * step;
        // faixa "só um executou"
        for (int i = 0; i < _columns.Count; i++)
        {
            var c = _columns[i];
            if ((c.A == null) == (c.B == null)) continue;
            float x = X(i);
            if (x + step < left || x > right) continue;
            using (var b = new SolidBrush(Theme.Alpha(Theme.Err, 0.10))) g.FillRectangle(b, x, top, step, lanesBottom - top);
            using (var b = new SolidBrush(Theme.Err)) g.FillRectangle(b, x, lanesBottom + Theme.S(2), step - Theme.S(2), Theme.S(3));
        }
        float Yof(StepInfo s, char side) => top + LaneIndex(s) * laneH + laneH * (side == 'a' ? 0.3f : 0.72f);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        foreach (var (side, color) in new[] { ('a', Theme.Acc2), ('b', Theme.Acc) })
        {
            using var pen = new Pen(Theme.Alpha(color, 0.45), Theme.Sf(1.2));
            PointF? last = null;
            for (int i = 0; i < _columns.Count; i++)
            {
                var s = side == 'a' ? _columns[i].A : _columns[i].B;
                if (s == null) continue;
                var p = new PointF(X(i) + step / 2, Yof(s, side));
                if (last is PointF q && p.X >= left && q.X <= right) g.DrawLine(pen, q, p);
                last = p;
            }
        }
        float h = laneH * 0.36f;
        for (int i = 0; i < _columns.Count; i++)
        {
            float x = X(i) + Theme.S(2);
            if (x + step < left || x > right) continue;
            foreach (var (side, color) in new[] { ('a', Theme.Acc2), ('b', Theme.Acc) })
            {
                var s = side == 'a' ? _columns[i].A : _columns[i].B;
                if (s == null) continue;
                bool isCur = i == _current && side == _side;
                var box = new RectangleF(x, Yof(s, side) - h / 2, Math.Max(Theme.Sf(4), step - Theme.S(4)), h);
                Theme.FillRound(g, isCur ? Theme.Rgb(0xffe3f3) : Theme.Alpha(color, i == _current ? 1.0 : 0.75), box, Theme.S(3));
                if (isCur)
                {
                    Theme.Glow(g, color, box, Theme.S(3), Theme.S(5), 0.6);
                    Theme.DrawRound(g, color, box, Theme.S(3), Theme.Sf(2));
                }
                _hits.Add((Rectangle.Round(box), side, s));
            }
        }
        g.SmoothingMode = SmoothingMode.None;
        if (_current is int k && k < _columns.Count)
        {
            var c = _columns[k];
            var s = (_side == 'b' ? c.B : c.A) ?? c.A ?? c.B;
            string only = c.A == null ? " · só B executou" : c.B == null ? " · só A executou" : "";
            string cap = s == null ? "" : $"{LaneOf(s)} · {s.Src}{only}";
            Theme.Text(g, cap, Theme.DataBold, c.A == null || c.B == null ? Theme.Err : Theme.Ink,
                new Rectangle(left, Height - captionH, right - left, captionH), TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
        }
    }
}
