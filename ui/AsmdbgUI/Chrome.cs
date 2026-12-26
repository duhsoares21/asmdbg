using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Reflection;

namespace AsmdbgUI;

/// <summary>Botao da barra superior (.btn dentro de .grp): icone em cima, rotulo embaixo.</summary>
public sealed class BarButton
{
    public BarButton(BarIcon icon, string label, string tip, Func<Task> action, string kbd = "", int labelPriority = 1, int overflow = 0)
    {
        Icon = icon; Label = label; Tip = tip; Action = action; Kbd = kbd; LabelPriority = labelPriority; Overflow = overflow;
    }
    public BarIcon Icon { get; set; }
    public string Label { get; set; }
    public string Tip { get; set; }
    public string Kbd { get; set; }
    public Func<Task> Action { get; }
    /// <summary>Maior = rotulo mantido por mais tempo quando falta espaco.</summary>
    public int LabelPriority { get; }
    /// <summary>Ordem de ida para o menu ⋯ quando nem os icones cabem (menor vai antes); 0 = fica sempre na barra.</summary>
    public int Overflow { get; }
    /// <summary>Outros textos que o rotulo assume: a largura ja conta com eles e a barra nao anda quando ele troca.</summary>
    public string[] OtherLabels { get; init; } = [];
    /// <summary>Acoes do ▾ ao lado do botao (null = separador).</summary>
    public IReadOnlyList<BarButton?> Menu { get; init; } = [];
    public bool Enabled { get; set; } = true;
    /// <summary>Falso: a acao nao existe neste projeto (ex.: voltar no tempo fora do DOS).</summary>
    public bool Visible { get; set; } = true;
    /// <summary>Alternancia ligada (ex.: modo foco).</summary>
    public bool Active { get; set; }
    /// <summary>Um ponto no icone: ha algo para ver (ex.: versao nova).</summary>
    public bool HasNews { get; set; }
    internal Rectangle Bounds, CaretBounds;
    internal bool ShowLabel;
}

/// <summary>Barra superior: logo, grupos de botoes e pilula de estado; no Synthwave, tambem sol listrado, cromado e horizonte.</summary>
public sealed class TopBar : NeonControl
{
    private readonly List<List<BarButton>> _groups = [];
    private readonly List<Rectangle> _groupRects = [];
    private RunState _state = RunState.None;
    private Rectangle _sun, _logo, _pill;
    private GraphicsPath? _logoPath;
    private (BarButton? Button, bool Caret) _hover, _down;
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private string? _tipText;
    private bool _layoutDirty = true;
    /// <summary>Botao ⋯: aparece so com acoes que nao couberam na barra.</summary>
    private readonly BarButton _more = new(BarIcon.More, "Mais", "Mais ações", () => Task.CompletedTask);
    private readonly List<BarButton> _overflowed = [];
    private readonly List<List<BarButton>> _shown = [];
    private BarButton? _menuOwner;
    private long _menuClosedAt;
    private int _tick;

    public TopBar()
    {
        BackColor = Color.Transparent;
        Theme.OnTick(OnTick);
        Disposed += (_, _) => Theme.OffTick(OnTick);
        Theme.SettingsChanged += OnSettings;
        Disposed += (_, _) => Theme.SettingsChanged -= OnSettings;
    }

    private void OnSettings() { _layoutDirty = true; Invalidate(); }

    /// <summary>Altura do conteudo (linha "top" do grid); o controle e um pouco mais alto para o horizonte.</summary>
    public static int BarH => Theme.S(54);
    public event Action<BarButton>? ButtonClicked;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public RunState State { get => _state; set { if (_state != value) { _state = value; _layoutDirty = true; Invalidate(); } } }

    private bool _editorMode;
    /// <summary>Modo Editor: nao ha processo, a pilula diz o modo.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool EditorMode { get => _editorMode; set { if (_editorMode != value) { _editorMode = value; _layoutDirty = true; Invalidate(); } } }

    public void SetGroups(IEnumerable<IEnumerable<BarButton>> groups)
    {
        _groups.Clear();
        foreach (var g in groups) _groups.Add(g.ToList());
        _layoutDirty = true;
        Invalidate();
    }

    public void Refresh(bool relayout = false) { if (relayout) _layoutDirty = true; Invalidate(); }

    protected override void OnResize(EventArgs e) { base.OnResize(e); _layoutDirty = true; }

    private string StateText(RunState s) => s switch
    {
        _ when _editorMode => "MODO EDITOR",
        RunState.Stopped => "PARADO",
        RunState.Running => "EXECUTANDO",
        RunState.Crash => "CRASH",
        _ => "SEM PROCESSO",
    };

    private const int IconPx = 18, CaretW = 16, MinLabeledW = 46, PlainW = 34;

    /// <summary>Rotulos desta prioridade para cima so somem depois de as acoes raras (Overflow ate RareActions) sairem.</summary>
    private const int MainLabels = 6, RareActions = 9;

    private static int ButtonWidth(BarButton b, bool label)
    {
        if (!label) return Theme.S(PlainW);
        int text = b.OtherLabels.Append(b.Label).Max(t => Theme.Measure(t, Theme.BarLabel).Width);
        return Math.Max(Theme.S(MinLabeledW), text + Theme.S(10));
    }

    private int PillWidth(RunState s) => Theme.SpacedWidth(StateText(s), Theme.State, 0.1) + Theme.S(24) + Theme.S(16);

    /// <summary>Botoes que ficam na barra com este nivel de recolhimento; os outros vao para `overflowed`.</summary>
    private List<List<BarButton>> Fit(int overflow, List<BarButton> overflowed)
    {
        overflowed.Clear();
        var shown = new List<List<BarButton>>();
        foreach (var g in _groups)
        {
            var stay = new List<BarButton>();
            foreach (var b in g.Where(b => b.Visible))
                (b.Overflow > 0 && b.Overflow <= overflow ? overflowed : stay).Add(b);
            if (stay.Count > 0) shown.Add(stay);
        }
        if (overflowed.Count > 0) shown.Add([_more]);
        return shown;
    }

    /// <summary>Grupos desenhados agora (o ⋯, se houver, e o ultimo).</summary>
    internal IReadOnlyList<IReadOnlyList<BarButton>> ShownGroups { get { if (_layoutDirty) DoLayout(); return _shown; } }
    internal Rectangle PillBounds { get { if (_layoutDirty) DoLayout(); return _pill; } }
    internal Rectangle LogoBounds { get { if (_layoutDirty) DoLayout(); return _logo; } }

    private void DoLayout()
    {
        _layoutDirty = false;
        int cy = BarH / 2;
        int x = Theme.S(4);
        if (Theme.Decoration)
        {
            _sun = new Rectangle(x + Theme.S(6), cy - Theme.S(21), Theme.S(42), Theme.S(42));
            x = _sun.Right;
        }
        else _sun = Rectangle.Empty;
        int withoutBrand = Theme.S(4);
        // logo: Orbitron Black 22px, letter-spacing .16em, italico por cisalhamento
        _logoPath?.Dispose();
        _logoPath = new GraphicsPath();
        float size = Theme.Sf(22);
        float lx = x + Theme.S(4) + Theme.S(4), sp = size * 0.16f;
        using (var fmt = StringFormat.GenericTypographic)
        {
            foreach (char ch in "ASMDBG")
            {
                using var gp = new GraphicsPath();
                gp.AddString(ch.ToString(), Theme.LogoFamily, (int)FontStyle.Regular, size, new PointF(lx, 0), fmt);
                var b = gp.GetBounds();
                _logoPath.AddPath(gp, false);
                lx = Math.Max(lx + size * 0.5f, b.Right) + sp;
            }
        }
        var lb = _logoPath.GetBounds();
        using (var m = new Matrix())
        {
            m.Translate(0, cy - (lb.Top + lb.Height / 2));
            _logoPath.Transform(m);
        }
        lb = _logoPath.GetBounds();
        using (var shear = new Matrix(1, 0, -0.2f, 1, 0.2f * (lb.Top + lb.Height / 2), 0)) _logoPath.Transform(shear);
        lb = _logoPath.GetBounds();
        _logo = Rectangle.Inflate(Rectangle.Ceiling(lb), Theme.S(8), Theme.S(6));
        x = (int)lb.Right + Theme.S(14);
        // pilula de estado a direita; os botoes contam com a mais larga, para nao mudar a cada passo
        int pw = PillWidth(_state);
        _pill = new Rectangle(Width - Theme.S(4) - pw, cy - Theme.S(16), pw, Theme.S(32));
        int limit = Width - Theme.S(4) - Enum.GetValues<RunState>().Max(PillWidth) - Theme.S(12);
        // sem espaco: tira rotulos secundarios, leva acoes raras para o ⋯, tira os rotulos principais, leva mais
        // acoes para o ⋯ e por fim tira o logo
        int threshold = 0, overflow = 0;
        int maxPri = _groups.SelectMany(g => g).Select(b => b.LabelPriority).DefaultIfEmpty(0).Max();
        int maxOver = _groups.SelectMany(g => g).Select(b => b.Overflow).DefaultIfEmpty(0).Max();
        List<List<BarButton>> shown;
        while (true)
        {
            shown = Fit(overflow, _overflowed);
            int total = shown.Sum(g => Theme.S(8) + g.Sum(b => ButtonWidth(b, b.LabelPriority > threshold) + (b.Menu.Count > 0 ? Theme.S(CaretW) : 0))
                + Theme.S(2) * (g.Count - 1)) + Theme.S(6) * (shown.Count - 1);
            if (x + total <= limit) break;
            if (threshold < MainLabels - 1) threshold++;
            else if (overflow < RareActions) overflow++;
            else if (threshold < maxPri) threshold++;
            else if (overflow < maxOver) overflow++;
            else if (x > withoutBrand) { x = withoutBrand; _sun = _logo = Rectangle.Empty; }
            else break;
        }
        foreach (var b in _groups.SelectMany(g => g).Append(_more)) b.Bounds = b.CaretBounds = Rectangle.Empty;
        _shown.Clear();
        _shown.AddRange(shown);
        _groupRects.Clear();
        int gh = Theme.S(46), bh = Theme.S(42);
        foreach (var g in _shown)
        {
            int gx = x;
            x += Theme.S(4);
            foreach (var b in g)
            {
                b.ShowLabel = b.LabelPriority > threshold;
                b.Bounds = new Rectangle(x, cy - bh / 2, ButtonWidth(b, b.ShowLabel), bh);
                x = b.Bounds.Right;
                if (b.Menu.Count > 0)
                {
                    b.CaretBounds = new Rectangle(x, b.Bounds.Y, Theme.S(CaretW), bh);
                    x = b.CaretBounds.Right;
                }
                x += Theme.S(2);
            }
            x += Theme.S(2);
            _groupRects.Add(new Rectangle(gx, cy - gh / 2, x - gx, gh));
            x += Theme.S(6);
        }
    }

    private double SunPeriod => _state == RunState.Running ? 0.35 : 1.6;
    private double GlowPeriod => _state switch { RunState.Running => 1, RunState.Crash => 0.5, _ => 4 };

    private void OnTick()
    {
        if (!Visible) return;
        _tick++;
        // parado o sol anda devagar (5 px/s): 15 quadros/s bastam; executando, 30
        bool sunFrame = _state == RunState.Running || (_tick & 1) == 0;
        if (Theme.Decoration && !_sun.IsEmpty && _state != RunState.None && sunFrame) Invalidate(Rectangle.Inflate(_sun, Theme.S(18), Theme.S(18)));
        if (Theme.Decoration) Invalidate(new Rectangle(0, Height - Theme.S(9), Width, Theme.S(9)));
        if (!Theme.Neon) return;   // o reflexo do logo tambem e do Synthwave
        double p = Theme.Time % 7 / 7;
        if (p > 0.70) Invalidate(_logo);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        if (_layoutDirty) DoLayout();
        var g = e.Graphics;
        var clip = e.ClipRectangle;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        // as animacoes invalidam so o sol, o logo e o horizonte: desenha apenas o que cruza o recorte
        if (Theme.Decoration && !_sun.IsEmpty && clip.IntersectsWith(Rectangle.Inflate(_sun, Theme.S(18), Theme.S(18)))) DrawSun(g);
        if (!_logo.IsEmpty && clip.IntersectsWith(_logo)) DrawLogo(g);
        for (int i = 0; i < _shown.Count; i++)
        {
            if (!clip.IntersectsWith(_groupRects[i])) continue;
            var gr = new RectangleF(_groupRects[i].X + 0.5f, _groupRects[i].Y + 0.5f, _groupRects[i].Width - 1, _groupRects[i].Height - 1);
            Theme.FillRound(g, Theme.Panel, gr, Theme.S(8));
            Theme.DrawRound(g, Theme.Line, gr, Theme.S(8));
            foreach (var b in _shown[i]) DrawButton(g, b);
        }
        if (clip.IntersectsWith(_pill)) DrawPill(g);
        if (Theme.Decoration && clip.Bottom > BarH) DrawHorizon(g);
    }

    private void DrawButton(Graphics g, BarButton b)
    {
        var r = b.Bounds;
        if (b.Active)
        {
            Theme.FillRound(g, Theme.Alpha(Theme.Acc2, 0.16), r, Theme.S(5));
            Theme.DrawRound(g, Theme.Alpha(Theme.Acc2, 0.6), new RectangleF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1), Theme.S(5));
        }
        if (b.Enabled) DrawHover(g, b, false);
        Color On(Color c) => b.Enabled ? c : Theme.Mix(Theme.Panel, c, 0.36f);
        Color ic = b.Icon switch
        {
            BarIcon.Run => Theme.Ok,
            BarIcon.Stop or BarIcon.Record => Theme.Err,
            _ => Theme.Current.BarIcon,
        };
        // todos os icones na mesma linha; se a barra inteira ficou sem rotulos, no meio da altura
        bool anyLabel = _shown.Any(s => s.Any(o => o.ShowLabel));
        int px = Theme.S(IconPx), lh = Theme.Measure("A", Theme.BarLabel).Height, gap = Theme.S(3);
        int iy = r.Y + (r.Height - px - (anyLabel ? gap + lh : 0)) / 2;
        BarIcons.Draw(g, b.Icon, new RectangleF(r.X + (r.Width - px) / 2, iy, px, px), On(ic));
        if (b.HasNews)
        {
            int dot = Theme.S(8);
            using var news = new SolidBrush(Theme.Warn);
            g.FillEllipse(news, r.X + (r.Width + px) / 2 - dot / 2, iy, dot, dot);
        }
        if (b.ShowLabel)
            Theme.Text(g, b.Label, Theme.BarLabel, On(Theme.Ink), r.X + (r.Width - Theme.Measure(b.Label, Theme.BarLabel).Width) / 2, iy + px + gap);
        if (b.CaretBounds.IsEmpty) return;
        DrawHover(g, b, true);
        int cs = Theme.S(14);
        BarIcons.Draw(g, BarIcon.Caret, new RectangleF(b.CaretBounds.X + (b.CaretBounds.Width - cs) / 2, iy + (px - cs) / 2, cs, cs), Theme.Mut);
    }

    private void DrawHover(Graphics g, BarButton b, bool caret)
    {
        bool down = _down == (b, caret);
        if (down || _hover == (b, caret))
            Theme.FillRound(g, down ? Theme.Alpha(Theme.Acc2, 0.24) : Theme.Sel, caret ? b.CaretBounds : b.Bounds, Theme.S(5));
    }

    private void DrawSun(Graphics g)
    {
        var r = _sun;
        bool anim = Theme.Motion && _state != RunState.None;
        double t = Theme.Time;
        double pulse = anim ? 0.5 - 0.5 * Math.Cos(2 * Math.PI * t / GlowPeriod) : 0.25;
        double alpha = _state == RunState.None ? 0.45 : 1;
        // brilho (drop-shadow que pulsa de magenta para laranja)
        Color glow = _state == RunState.Crash ? Theme.Err : Theme.Mix(Theme.Acc, Theme.Rgb(0xff8a3d), (float)pulse);
        float spread = Theme.Sf(6 + 10 * pulse);
        for (int i = 6; i >= 1; i--)
        {
            float k = spread * i / 6;
            using var b = new SolidBrush(Theme.Alpha(glow, alpha * (0.10 + 0.06 * pulse) * (1 - i / 7.0)));
            g.FillEllipse(b, r.X - k, r.Y - k, r.Width + 2 * k, r.Height + 2 * k);
        }
        // corpo: metade de cima cheia, metade de baixo em faixas de 5 px a cada 8 px descendo
        float band = Theme.Sf(8), solid = Theme.Sf(5);
        double off = anim ? (t / SunPeriod % 1) * band : 0;
        using var clip = new Region(new RectangleF(r.X, r.Y, r.Width, r.Height * 0.48f));
        for (float y = r.Y - band + (float)off; y < r.Bottom; y += band)
            clip.Union(new RectangleF(r.X, y, r.Width, solid));
        var oldClip = g.Clip;
        g.SetClip(clip, CombineMode.Intersect);
        Color[] cols = _state == RunState.Crash
            ? [Theme.Rgb(0xff9a9a), Theme.Rgb(0xff4d6d), Theme.Rgb(0x8a0030)]
            : [Theme.Rgb(0xffe14d), Theme.Rgb(0xff8a3d), Theme.Rgb(0xff3ea5)];
        using (var lg = new LinearGradientBrush(new Rectangle(r.X, r.Y - 1, r.Width, r.Height + 2), Color.White, Color.White, 90f))
        {
            lg.InterpolationColors = new ColorBlend
            {
                Colors = cols.Select(c => Theme.Alpha(c, alpha)).ToArray(),
                Positions = [0f, _state == RunState.Crash ? 0.5f : 0.45f, 1f],
            };
            g.FillEllipse(lg, r);
        }
        g.Clip = oldClip;
        oldClip.Dispose();
    }

    private void DrawLogo(Graphics g)
    {
        if (_logoPath == null) return;
        if (!Theme.Neon)
        {
            using var ink = new SolidBrush(Theme.Ink);
            g.FillPath(ink, _logoPath);
            return;
        }
        var lb = _logoPath.GetBounds();
        // drop-shadow magenta
        for (int w = 8; w >= 2; w -= 2)
        {
            using var pen = new Pen(Theme.Alpha(Theme.Acc, 0.07), Theme.Sf(w)) { LineJoin = LineJoin.Round };
            g.DrawPath(pen, _logoPath);
        }
        using (var lg = new LinearGradientBrush(new RectangleF(lb.X, lb.Y - 1, lb.Width, lb.Height + 2), Color.White, Color.White, 90f))
        {
            lg.InterpolationColors = new ColorBlend
            {
                Colors = [Theme.Rgb(0xffffff), Theme.Rgb(0xc9f4ff), Theme.Rgb(0x38c8ff), Theme.Rgb(0x2a0b4a), Theme.Rgb(0x7a2cff), Theme.Rgb(0xff3ea5), Theme.Rgb(0xffd1f0)],
                Positions = [0f, 0.28f, 0.50f, 0.51f, 0.62f, 0.80f, 1f],
            };
            g.FillPath(lg, _logoPath);
        }
        // reflexo que atravessa o logo (ultimos 28% de um ciclo de 7 s)
        if (!Theme.Motion) return;
        double p = Theme.Time % 7 / 7;
        if (p < 0.72) return;
        double k = Theme.EaseOut((p - 0.72) / 0.28);
        float bw = lb.Width * 0.22f;
        float cx = (float)(lb.Left - bw + k * (lb.Width + 2 * bw));
        var br = new RectangleF(cx - bw / 2, lb.Top - 4, bw, lb.Height + 8);
        using var shine = new LinearGradientBrush(br, Color.Transparent, Color.Transparent, 15f)
        {
            InterpolationColors = new ColorBlend
            {
                Colors = [Color.Transparent, Color.FromArgb(242, 255, 255, 255), Color.Transparent],
                Positions = [0f, 0.5f, 1f],
            },
        };
        var old = g.Clip;
        g.SetClip(_logoPath, CombineMode.Intersect);
        g.FillRectangle(shine, br);
        g.Clip = old;
        old.Dispose();
    }

    private void DrawPill(Graphics g)
    {
        var r = new RectangleF(_pill.X + 0.5f, _pill.Y + 0.5f, _pill.Width - 1, _pill.Height - 1);
        float rad = r.Height / 2;
        Theme.FillRound(g, Theme.Panel, r, rad);
        Theme.InnerGlow(g, Theme.Acc, r, rad, Theme.S(12), 0.25);
        Theme.DrawRound(g, Theme.Neon ? Theme.Alpha(Theme.Acc, 0.5) : Theme.Line, r, rad);
        Color dot = _editorMode ? Theme.Acc2 : _state switch { RunState.Running => Theme.Ok, RunState.Crash => Theme.Err, RunState.Stopped => Theme.Warn, _ => Theme.Dim };
        float cx = _pill.X + Theme.S(16), cy = _pill.Y + _pill.Height / 2f, d = Theme.Sf(8);
        for (int i = Theme.Neon ? 4 : 0; i >= 1; i--)
        {
            float k = Theme.Sf(2.5 * i);
            using var gb = new SolidBrush(Theme.Alpha(dot, 0.12));
            g.FillEllipse(gb, cx - d / 2 - k, cy - d / 2 - k, d + 2 * k, d + 2 * k);
        }
        using (var b = new SolidBrush(dot)) g.FillEllipse(b, cx - d / 2, cy - d / 2, d, d);
        int ty = _pill.Y + (_pill.Height - Theme.Measure("A", Theme.State).Height) / 2;
        Theme.Spaced(g, StateText(_state), Theme.State, Theme.Ink, (int)(cx + Theme.S(12)), ty, 0.1);
    }

    private void DrawHorizon(Graphics g)
    {
        int y = BarH + Theme.S(4);
        var lr = new Rectangle(0, y, Math.Max(1, Width), 1);
        using (var lg = new LinearGradientBrush(lr, Color.Transparent, Color.Transparent, 0f))
        {
            lg.InterpolationColors = new ColorBlend
            {
                Colors = [Color.Transparent, Theme.Alpha(Theme.Acc, 0.45), Theme.Alpha(Theme.Acc2, 0.45), Color.Transparent],
                Positions = [0f, 0.2f, 0.8f, 1f],
            };
            g.FillRectangle(lg, lr);
        }
        if (!Theme.Motion) return;
        double p = Theme.Time % 5.5 / 5.5;
        float w = Theme.Sf(180), h = Theme.Sf(4);
        float x = (float)(-Theme.Sf(200) + p * (Width + Theme.Sf(220)));
        using var path = new GraphicsPath();
        path.AddEllipse(x, y - h / 2 + 0.5f, w, h);
        using var pg = new PathGradientBrush(path)
        {
            CenterColor = Color.White,
            SurroundColors = [Color.Transparent],
            FocusScales = new PointF(0.2f, 0.2f),
        };
        g.FillPath(pg, path);
    }

    private (BarButton? Button, bool Caret) Hit(Point p)
    {
        if (_layoutDirty) DoLayout();
        foreach (var b in _shown.SelectMany(g => g))
        {
            if (b.Bounds.Contains(p)) return (b, false);
            if (b.CaretBounds.Contains(p)) return (b, true);
        }
        return (null, false);
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        var h = Hit(e.Location);
        if (h != _hover) { _hover = h; Invalidate(); }
        var b = h.Button;
        Cursor = b != null && (h.Caret || b.Enabled) ? Cursors.Hand : Cursors.Default;
        string? tip = b == null ? null : h.Caret ? "Mais opções: " + b.Label
            : b.Tip + (b.Kbd.Length > 0 && !b.Tip.Contains(ShortcutText(b.Kbd), StringComparison.Ordinal) ? $" ({ShortcutText(b.Kbd)})" : "");
        if (tip != _tipText) { _tipText = tip; _tip.SetToolTip(this, tip); }
    }

    protected override void OnMouseLeave(EventArgs e) { _hover = _down = default; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnMouseDown(MouseEventArgs e)
    {
        _down = Hit(e.Location);
        // o clique que fechou o menu deste mesmo botao so fecha, nao abre de novo
        if (_down.Button != null && _down.Button == _menuOwner && Environment.TickCount64 - _menuClosedAt < 200) _down = default;
        Invalidate();
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        var hit = Hit(e.Location);
        bool fire = hit.Button != null && hit == _down;
        _down = default;
        Invalidate();
        if (!fire) return;
        var b = hit.Button!;
        if (hit.Caret) ShowMenu(b, b.CaretBounds, b.Menu);
        else if (b == _more) ShowMenu(b, b.Bounds, OverflowItems());
        else if (b.Enabled) ButtonClicked?.Invoke(b);
    }

    /// <summary>Acoes que nao couberam, cada uma seguida das do ▾ dela.</summary>
    internal List<BarButton?> OverflowItems() => _overflowed.SelectMany(b => b.Menu.Where(m => m != null).Prepend(b)).ToList();

    private void ShowMenu(BarButton owner, Rectangle at, IReadOnlyList<BarButton?> items)
    {
        var menu = BuildMenu(items);
        menu.Closed += (_, _) =>
        {
            (_menuOwner, _menuClosedAt) = (owner, Environment.TickCount64);
            BeginInvoke(menu.Dispose);
        };
        menu.Show(this, new Point(at.Left, at.Bottom));
    }

    internal ContextMenuStrip BuildMenu(IReadOnlyList<BarButton?> items)
    {
        var menu = Theme.MakeMenu();
        menu.ShowImageMargin = true;
        int px = Theme.S(16);
        menu.ImageScalingSize = new Size(px, px);
        foreach (var b in items)
        {
            if (b == null) { menu.Items.Add(new ToolStripSeparator()); continue; }
            if (!b.Visible) continue;
            var image = new Bitmap(px, px);
            using (var g = Graphics.FromImage(image)) BarIcons.Draw(g, b.Icon, new RectangleF(0, 0, px, px), Theme.Current.BarIcon);
            var item = new ToolStripMenuItem(b.Label, image, (_, _) => ButtonClicked?.Invoke(b))
            {
                Enabled = b.Enabled,
                ShortcutKeyDisplayString = ShortcutText(b.Kbd),
                ToolTipText = b.Tip,
            };
            item.Disposed += (_, _) => image.Dispose();
            menu.Items.Add(item);
        }
        return menu;
    }

    private static string ShortcutText(string kbd) => kbd.Replace("^", "Ctrl+").Replace("⇧", "Shift+");
}

/// <summary>Barra de status (gradiente magenta→ciano), com os interruptores de decoracao e movimento.</summary>
public sealed class StatusView : NeonControl
{
    private string _state = "sem projeto", _loc = "", _rsp = "", _right = "gdb/mi · nasm", _server = "";
    private bool _rspBad, _serverProblem;
    private int _steps;
    private Rectangle _decoChip, _motionChip, _serverArea;
    private readonly ToolTip _tip = Theme.MakeToolTip();

    public StatusView()
    {
        BackColor = Color.Transparent;
        Font = Theme.Mono(11);
        _tip.SetToolTip(this, Theme.Neon ? "Clique em decoração / movimento para ligar ou desligar os efeitos"
            : "Clique em movimento para ligar ou desligar as animações");
        Theme.SettingsChanged += Invalidate;
        Disposed += (_, _) => Theme.SettingsChanged -= Invalidate;
    }

    public void Set(string? state = null, string? loc = null, string? rsp = null, bool? rspBad = null, int? steps = null, string? right = null)
    {
        _state = state ?? _state; _loc = loc ?? _loc; _rsp = rsp ?? _rsp; _rspBad = rspBad ?? _rspBad; _steps = steps ?? _steps; _right = right ?? _right;
        Invalidate();
    }

    public string StateText => _state;
    public string LocationText => _loc;
    public string DetailText => _rsp;
    public string ServerText => _server;
    /// <summary>Clique no estado do language server (Modo Editor).</summary>
    public event Action? ServerClicked;

    public void SetServer(string text, bool problem)
    {
        if (text == _server && problem == _serverProblem) return;
        (_server, _serverProblem) = (text, problem);
        Invalidate();
    }

    private bool _editorMode;
    /// <summary>Modo Editor: sem a contagem de passos.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool EditorMode { get => _editorMode; set { _editorMode = value; Invalidate(); } }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = new RectangleF(0, 0, Width, Height);
        using (var lg = new LinearGradientBrush(r, Theme.Alpha(Theme.Acc, 0.12), Theme.Alpha(Theme.Acc2, 0.08), 0f))
        using (var p = Theme.Round(r, Theme.S(4)))
            g.FillPath(lg, p);
        int x = Theme.S(10);
        int cy = Height / 2;
        int th = Theme.Measure("A", Font).Height;
        int ty = cy - th / 2;
        if (Theme.Decoration)
        {
            Theme.Text(g, "●", Font, Theme.Err, x, cy - Theme.Measure("●", Font).Height / 2);
            x += Theme.Measure("●", Font).Width + Theme.S(5);
            x = Theme.Spaced(g, "REC", Theme.TitleSmall, Theme.Acc2, x, cy - Theme.Measure("R", Theme.TitleSmall).Height / 2, 0.14) + Theme.S(18);
        }
        // direita primeiro, para saber quanto sobra
        int rx = Width - Theme.S(10);
        var rsz = Theme.Measure(_right, Font);
        rx -= rsz.Width;
        Theme.Text(g, _right, Font, Theme.Dim, rx, ty);
        rx -= Theme.S(18);
        _motionChip = Chip(g, ref rx, "movimento", Theme.Motion, cy);
        if (Theme.Neon)
        {
            rx -= Theme.S(6);
            _decoChip = Chip(g, ref rx, "decoração", Theme.Decoration, cy);
        }
        int limit = rx - Theme.S(18);
        _serverArea = Rectangle.Empty;
        foreach (var (text, color) in new[] { (_state, Theme.Ink), (_loc, Theme.Mut), (_rsp, _rspBad ? Theme.Err : Theme.Mut), (_editorMode ? _server : $"passos: {_steps}", _editorMode && _serverProblem ? Theme.Warn : Theme.Mut) })
        {
            if (text.Length == 0) continue;
            int w = Theme.Measure(text, Font).Width;
            if (x >= limit) break;
            Theme.Text(g, text, Font, color, new Rectangle(x, 0, Math.Min(w + 2, limit - x), Height));
            if (_editorMode && ReferenceEquals(text, _server)) _serverArea = new Rectangle(x, 0, Math.Min(w, limit - x), Height);
            x += w + Theme.S(18);
        }
    }

    private Rectangle Chip(Graphics g, ref int right, string text, bool on, int cy)
    {
        string t = (on ? "■ " : "□ ") + text;
        var sz = Theme.Measure(t, Font);
        var r = new Rectangle(right - sz.Width - Theme.S(12), cy - Theme.S(9), sz.Width + Theme.S(12), Theme.S(18));
        Theme.DrawRound(g, on ? Theme.Alpha(Theme.Acc2, 0.5) : Theme.Line, r, Theme.S(4));
        Theme.Text(g, t, Font, on ? Theme.Acc2 : Theme.Dim, r.X + Theme.S(6), cy - sz.Height / 2);
        right = r.X;
        return r;
    }

    protected override void OnMouseMove(MouseEventArgs e) =>
        Cursor = _decoChip.Contains(e.Location) || _motionChip.Contains(e.Location) || _serverArea.Contains(e.Location) ? Cursors.Hand : Cursors.Default;

    protected override void OnMouseUp(MouseEventArgs e)
    {
        if (_decoChip.Contains(e.Location)) Theme.Decoration = !Theme.Decoration;
        else if (_motionChip.Contains(e.Location)) Theme.Motion = !Theme.Motion;
        else if (_serverArea.Contains(e.Location)) ServerClicked?.Invoke();
    }
}

/// <summary>Aviso passageiro no alto (.toast): BREAKPOINT, ANALISE COMPLETA, CRASH.</summary>
public sealed class Toast : NeonControl
{
    private string _text = "";
    private double _shownAt, _until;
    private readonly System.Windows.Forms.Timer _hide = new();

    public Toast()
    {
        Visible = false;
        SetStyle(ControlStyles.Selectable, false);
        _hide.Tick += (_, _) => { _hide.Stop(); Visible = false; };
        Theme.OnTick(OnTick);
        Disposed += (_, _) => { Theme.OffTick(OnTick); _hide.Dispose(); };
    }

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Top0 { get; set; }

    public void Show(string text, int ms = 1800)
    {
        _text = text;
        var sz = Theme.Measure(text, Theme.State);
        int w = Theme.SpacedWidth(text, Theme.State, 0.14) + Theme.S(44);
        Size = new Size(w, sz.Height + Theme.S(22));
        _shownAt = Theme.Time;
        _until = _shownAt + ms / 1000.0;
        Place();
        Visible = true;
        BringToFront();
        _hide.Stop();
        _hide.Interval = ms;
        _hide.Start();
        Invalidate();
    }

    public void Place()
    {
        if (Parent == null) return;
        double k = Theme.Motion ? Theme.EaseOut((Theme.Time - _shownAt) / 0.35) : 1;
        Location = new Point((Parent.ClientSize.Width - Width) / 2, Top0 - (int)(Theme.S(20) * (1 - k)));
    }

    private void OnTick()
    {
        if (Visible && Theme.Time - _shownAt < 0.4) Place();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Bg);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = new RectangleF(0.5f, 0.5f, Width - 1, Height - 1);
        Theme.FillRound(g, Theme.Panel, r, Theme.S(6));
        Theme.InnerGlow(g, Theme.Acc2, r, Theme.S(6), Theme.S(12), 0.4);
        Theme.DrawRound(g, Theme.Acc2, r, Theme.S(6));
        int ty = (Height - Theme.Measure("A", Theme.State).Height) / 2;
        Theme.Spaced(g, _text, Theme.State, Theme.Ink, Theme.S(22), ty, 0.14);
    }
}

/// <summary>Tela de abertura (boot) do mockup; qualquer tecla ou clique pula.</summary>
public sealed class BootOverlay : NeonControl
{
    private readonly string[] _lines;
    private int _shown;
    private readonly System.Windows.Forms.Timer _timer = new() { Interval = 90 };
    public event Action? Finished;

    public BootOverlay(string[] lines)
    {
        _lines = lines;
        BackColor = Theme.Bg;
        Dock = DockStyle.Fill;
        Font = Theme.Mono(15);
        _timer.Tick += (_, _) =>
        {
            if (_shown < _lines.Length) { _shown++; Invalidate(); }
            else if (_shown++ > _lines.Length + 7) Close();
        };
        Disposed += (_, _) => _timer.Dispose();
    }

    public void Start() { _timer.Start(); }

    public void Close()
    {
        if (IsDisposed) return;
        _timer.Stop();
        Finished?.Invoke();
        Parent?.Controls.Remove(this);
        Dispose();
    }

    protected override void OnMouseDown(MouseEventArgs e) => Close();

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Bg);
        int lh = (int)(Font.Height * 1.25);
        int w = Math.Min(Theme.S(720), (int)(Width * 0.9));
        int x = (Width - w) / 2, y = (Height - lh * _lines.Length) / 2 - Theme.S(20);
        for (int i = 0; i < Math.Min(_shown, _lines.Length); i++)
        {
            string l = _lines[i];
            Color c = l.Contains(">>>", StringComparison.Ordinal) ? Theme.Acc : l.Contains('█') || l.Contains('▀') ? Theme.Acc2 : Theme.Ink;
            Theme.Text(g, l, Font, c, x, y + i * lh);
        }
        string skip = "qualquer tecla para pular";
        var sz = Theme.Measure(skip, Theme.UiTiny);
        Theme.Text(g, skip, Theme.UiTiny, Theme.Mut, (Width - sz.Width) / 2, Height - Theme.S(36));
    }

    public static string Version => Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "0.1.0";
}

/// <summary>Grid da direcao E (4 colunas): topo, lateral, codigo, registradores/pilha de chamadas, torre RSP,
/// abas de baixo e status. Os vaos de 8 px entre os paineis sao arrastaveis. Pinta o fundo (gradientes,
/// estrelas e sombras dos paineis) num bitmap em cache.</summary>
public sealed class ShellLayout : Control
{
    private readonly TopBar _top;
    private readonly StatusView _status;
    private readonly Pane _side, _code, _regs, _frames, _stack, _bottom;
    private Bitmap? _bg;
    private int _sideW, _rightW, _stackW, _bottomH, _regsPct;
    private string? _drag;
    private Point _dragStart;
    private int _dragValue;
    private Point _offset;
    private Rectangle _rSide, _rCode, _rRegs, _rFrames, _rStack, _rBottom;
    private bool _focusMode, _editorMode;

    /// <summary>Modo foco: so a barra de acoes e o codigo. Os tamanhos dos outros paineis ficam guardados.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool FocusMode
    {
        get => _focusMode;
        set
        {
            if (_focusMode == value) return;
            _focusMode = value;
            ShowPanes();
        }
    }

    /// <summary>Modo Editor: sem os paineis do depurador (registradores, pilha de chamadas e torre). A barra de status
    /// continua visivel no foco: e ela que mostra a linha e a linguagem.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool EditorMode
    {
        get => _editorMode;
        set
        {
            if (_editorMode == value) return;
            _editorMode = value;
            ShowPanes();
        }
    }

    private void ShowPanes()
    {
        SuspendLayout();
        foreach (var c in new Control[] { _side, _bottom }) c.Visible = !_focusMode;
        foreach (var c in new Control[] { _regs, _frames, _stack }) c.Visible = !_focusMode && !_editorMode;
        _status.Visible = !_focusMode || _editorMode;
        ResumeLayout(false);
        PerformLayout();
    }

    public ShellLayout(TopBar top, StatusView status, Pane side, Pane code, Pane regs, Pane frames, Pane stack, Pane bottom)
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Bg;
        (_top, _status, _side, _code, _regs, _frames, _stack, _bottom) = (top, status, side, code, regs, frames, stack, bottom);
        Controls.AddRange([stack, bottom, frames, regs, code, side, status, top]);
        _sideW = Theme.LayoutValue("side", 230);
        _rightW = Theme.LayoutValue("right", 340);
        _stackW = Theme.LayoutValue("stack", 260);
        _bottomH = Theme.LayoutValue("bottom", 270);
        _regsPct = Theme.LayoutValue("regs", 644); // flex 1.45 : 0.8
        Theme.SettingsChanged += OnSettings;
        Disposed += (_, _) => { Theme.SettingsChanged -= OnSettings; _bg?.Dispose(); };
    }

    private void OnSettings() { InvalidateBackground(); }

    private void InvalidateBackground() { _bg?.Dispose(); _bg = null; Invalidate(true); }

    private static int Pad => Theme.S(8);
    private static int Gap => Theme.S(8);

    protected override void OnLayout(LayoutEventArgs levent)
    {
        if (_top == null) return; // chamado pelo construtor base
        int pad = Pad, gap = Gap;
        int W = Width - 2 * pad;
        int topH = TopBar.BarH, statusH = Theme.S(24);
        int sideW = Theme.S(_sideW), rightW = _editorMode ? 0 : Theme.S(_rightW), stackW = _editorMode ? 0 : Theme.S(_stackW);
        int gaps = (_editorMode ? 1 : 3) * gap; // um vao antes de cada painel ao lado do codigo
        int minCode = Theme.S(280);
        int over = sideW + rightW + stackW + gaps + minCode - W;
        if (over > 0)
        {
            double k = Math.Max(0.3, 1 - (double)over / Math.Max(1, sideW + rightW + stackW));
            sideW = (int)(sideW * k); rightW = (int)(rightW * k); stackW = (int)(stackW * k);
        }
        int codeW = Math.Max(Theme.S(120), W - sideW - rightW - stackW - gaps);
        int mainTop = pad + topH + gap;
        int statusTop = Height - pad - statusH;
        if (_focusMode)
        {
            _rSide = _rRegs = _rFrames = _rStack = _rBottom = Rectangle.Empty;
            int codeBottom = _editorMode ? statusTop - gap : Height - pad;
            _rCode = new Rectangle(pad + _offset.X, mainTop + _offset.Y, W, Math.Max(Theme.S(200), codeBottom - mainTop));
            if (_editorMode) _status.Bounds = new Rectangle(pad + _offset.X, statusTop + _offset.Y, W, statusH);
            _top.Bounds = new Rectangle(pad + _offset.X, pad + _offset.Y, W, topH + Theme.S(9));
            _code.Bounds = _rCode;
            FinishLayout();
            return;
        }
        int contentH = Math.Max(Theme.S(200), statusTop - gap - mainTop);
        int bottomH = Math.Clamp(Theme.S(_bottomH), Theme.S(90), Math.Max(Theme.S(90), contentH - Theme.S(140)));
        int midH = contentH - bottomH - gap;
        int x = pad + _offset.X, y0 = _offset.Y;
        _rSide = new Rectangle(x, mainTop + y0, sideW, contentH);
        _rCode = new Rectangle(_rSide.Right + gap, mainTop + y0, codeW, midH);
        if (_editorMode)
        {
            _rRegs = _rFrames = _rStack = Rectangle.Empty;
            _rBottom = new Rectangle(_rCode.X, _rCode.Bottom + gap, codeW, bottomH);
        }
        else LayoutDebugPanes(mainTop + y0, contentH, midH, bottomH, rightW, stackW);
        _top.Bounds = new Rectangle(pad + _offset.X, pad + y0, W, topH + Theme.S(9));
        _status.Bounds = new Rectangle(pad + _offset.X, statusTop + y0, W, statusH);
        _side.Bounds = _rSide; _code.Bounds = _rCode; _bottom.Bounds = _rBottom;
        FinishLayout();
    }

    private void LayoutDebugPanes(int top, int contentH, int midH, int bottomH, int rightW, int stackW)
    {
        int gap = Gap;
        int regsH = Math.Clamp((midH - gap) * _regsPct / 1000, Theme.S(80), Math.Max(Theme.S(80), midH - gap - Theme.S(60)));
        _rRegs = new Rectangle(_rCode.Right + gap, top, rightW, regsH);
        _rFrames = new Rectangle(_rRegs.X, _rRegs.Bottom + gap, rightW, midH - regsH - gap);
        _rStack = new Rectangle(_rRegs.Right + gap, top, stackW, contentH);
        _rBottom = new Rectangle(_rCode.X, _rCode.Bottom + gap, _rRegs.Right - _rCode.X, bottomH);
        _regs.Bounds = _rRegs; _frames.Bounds = _rFrames; _stack.Bounds = _rStack;
    }

    private void FinishLayout()
    {
        _top.SendToBack();
        foreach (Control c in Controls) if (c is Toast t) { t.Top0 = Theme.S(150); t.Place(); }
        _bg?.Dispose();
        _bg = null;
        Invalidate();
    }

    private Bitmap Background()
    {
        if (_bg != null && _bg.Size == ClientSize) return _bg;
        _bg?.Dispose();
        _bg = new Bitmap(Math.Max(1, Width), Math.Max(1, Height));
        using var g = Graphics.FromImage(_bg);
        g.Clear(Theme.Bg);
        if (!Theme.Neon) return _bg;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        // radial-gradient(1200x500 at 70% -10%, acc .14) e (900x600 at 0% 110%, acc2 .10)
        Radial(g, new RectangleF(Width * 0.7f - Theme.S(600), -Height * 0.1f - Theme.S(250), Theme.S(1200), Theme.S(500)), Theme.Alpha(Theme.Acc, 0.14));
        Radial(g, new RectangleF(-Theme.S(450), Height * 1.1f - Theme.S(300), Theme.S(900), Theme.S(600)), Theme.Alpha(Theme.Acc2, 0.10));
        if (Theme.Decoration)
        {
            foreach (var (px, py, a) in new[] { (0.12f, 0.20f, 0.53), (0.33f, 0.08f, 0.40), (0.64f, 0.14f, 0.53), (0.82f, 0.30f, 0.33), (0.91f, 0.06f, 0.53), (0.47f, 0.93f, 0.33), (0.22f, 0.62f, 0.27) })
            {
                using var b = new SolidBrush(Theme.Alpha(Color.White, a));
                g.FillEllipse(b, Width * px, Height * py, Theme.Sf(1.6), Theme.Sf(1.6));
            }
        }
        // sombra dos paineis: 0 8px 30px rgba(0,0,0,.35) + anel magenta .05
        foreach (var r in new[] { _rSide, _rCode, _rRegs, _rFrames, _rStack, _rBottom })
        {
            if (r.IsEmpty) continue; // escondido no modo foco ou no Modo Editor
            for (int i = 6; i >= 1; i--)
            {
                float k = Theme.Sf(30) * i / 6f / 2;
                var rr = new RectangleF(r.X - k, r.Y + Theme.S(8) - k, r.Width + 2 * k, r.Height + 2 * k);
                Theme.FillRound(g, Color.FromArgb((int)(0.35 * 255 / 7), 0, 0, 0), rr, Theme.S(6) + k);
            }
            Theme.DrawRound(g, Theme.Alpha(Theme.Acc, 0.05), new RectangleF(r.X - 1, r.Y - 1, r.Width + 1, r.Height + 1), Theme.S(7));
        }
        return _bg;
    }

    private static void Radial(Graphics g, RectangleF r, Color c)
    {
        using var path = new GraphicsPath();
        path.AddEllipse(r);
        using var pg = new PathGradientBrush(path)
        {
            CenterColor = c,
            SurroundColors = [Color.FromArgb(0, c)],
            FocusScales = new PointF(0f, 0f),
        };
        // transparente a partir de 60% do raio
        pg.InterpolationColors = new ColorBlend { Colors = [Color.FromArgb(0, c), Color.FromArgb(0, c), c], Positions = [0f, 0.4f, 1f] };
        g.FillPath(pg, path);
    }

    protected override void OnPaintBackground(PaintEventArgs e) { }

    protected override void OnPaint(PaintEventArgs e)
    {
        e.Graphics.DrawImage(Background(), e.ClipRectangle, e.ClipRectangle, GraphicsUnit.Pixel);
    }

    // ── divisores (vaos entre paineis) ──
    private string? HitGap(Point p)
    {
        if (_focusMode) return null;
        int gap = Gap;
        if (p.Y >= _rSide.Y && p.Y < _rSide.Bottom && p.X >= _rSide.Right && p.X < _rSide.Right + gap) return "side";
        if (!_editorMode && p.Y >= _rCode.Y && p.Y < _rCode.Bottom && p.X >= _rCode.Right && p.X < _rCode.Right + gap) return "right";
        if (p.Y >= _rStack.Y && p.Y < _rStack.Bottom && p.X >= _rStack.X - gap && p.X < _rStack.X) return "stack";
        if (p.X >= _rBottom.X && p.X < _rBottom.Right && p.Y >= _rBottom.Y - gap && p.Y < _rBottom.Y) return "bottom";
        if (p.X >= _rRegs.X && p.X < _rRegs.Right && p.Y >= _rRegs.Bottom && p.Y < _rFrames.Y) return "regs";
        return null;
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        _drag = HitGap(e.Location);
        if (_drag == null) return;
        _dragStart = e.Location;
        _dragValue = _drag switch { "side" => _sideW, "right" => _rightW, "stack" => _stackW, "bottom" => _bottomH, _ => _regsPct };
        Capture = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (_drag != null)
        {
            int dx = (int)((e.X - _dragStart.X) / Theme.Scale), dy = (int)((e.Y - _dragStart.Y) / Theme.Scale);
            switch (_drag)
            {
                case "side": _sideW = Math.Clamp(_dragValue + dx, 140, 520); break;
                case "right": _rightW = Math.Clamp(_dragValue - dx, 220, 700); break;
                case "stack": _stackW = Math.Clamp(_dragValue - dx, 160, 520); break;
                case "bottom": _bottomH = Math.Clamp(_dragValue - dy, 90, 900); break;
                case "regs":
                    int midH = _rFrames.Bottom - _rRegs.Y;
                    _regsPct = Math.Clamp(_dragValue + (int)((e.Y - _dragStart.Y) * 1000.0 / Math.Max(1, midH)), 150, 900);
                    break;
            }
            PerformLayout();
            return;
        }
        Cursor = HitGap(e.Location) switch
        {
            "side" or "right" or "stack" => Cursors.VSplit,
            "bottom" or "regs" => Cursors.HSplit,
            _ => Cursors.Default,
        };
    }

    protected override void OnMouseLeave(EventArgs e)
    {
        if (_drag == null) Cursor = Cursors.Default;
        base.OnMouseLeave(e);
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        if (_drag == null) return;
        _drag = null;
        Capture = false;
        Cursor = HitGap(e.Location) switch
        {
            "side" or "right" or "stack" => Cursors.VSplit,
            "bottom" or "regs" => Cursors.HSplit,
            _ => Cursors.Default,
        };
        Theme.SetLayoutValue("side", _sideW);
        Theme.SetLayoutValue("right", _rightW);
        Theme.SetLayoutValue("stack", _stackW);
        Theme.SetLayoutValue("bottom", _bottomH);
        Theme.SetLayoutValue("regs", _regsPct);
        Theme.SaveSettings();
    }

    /// <summary>Tremida curta da tela no crash (body.glitch do mockup).</summary>
    public async void Glitch()
    {
        if (!Theme.Motion) return;
        foreach (var (dx, dy) in new[] { (-6, 2), (5, -2), (-3, 1), (2, 0), (0, 0) })
        {
            _offset = new Point(Theme.S(dx), Theme.S(dy));
            PerformLayout();
            await Task.Delay(100);
        }
    }
}
