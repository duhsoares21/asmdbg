using System.ComponentModel;
using System.Drawing.Drawing2D;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Painel do mockup v3 (.pane + .ph): titulo em Orbitron, "migalha" em texto normal e um texto a
/// direita (chip). O conteudo fica abaixo do cabecalho.</summary>
public class FlowPane : Panel
{
    private string _title = "", _crumb = "", _chip = "";

    public FlowPane(string title)
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint |
                 ControlStyles.ResizeRedraw | ControlStyles.SupportsTransparentBackColor, true);
        BackColor = Color.Transparent;
        _title = title;
        int p = Theme.S(2);
        Padding = new Padding(p, HeaderH + 1, p, p);
    }

    public static int HeaderH => Theme.S(30);

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Crumb { get => _crumb; set { if (_crumb != value) { _crumb = value; Invalidate(new Rectangle(0, 0, Width, HeaderH)); } } }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Chip { get => _chip; set { if (_chip != value) { _chip = value; Invalidate(new Rectangle(0, 0, Width, HeaderH)); } } }

    /// <summary>Area do texto da direita (para clique: ex. escolher o marcador de frame).</summary>
    public Rectangle ChipBounds { get; private set; }
    public event Action? ChipClicked;

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (ChipClicked != null && ChipBounds.Contains(e.Location)) ChipClicked();
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        Cursor = ChipClicked != null && ChipBounds.Contains(e.Location) ? Cursors.Hand : Cursors.Default;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = new RectangleF(0.5f, 0.5f, Width - 1f, Height - 1f);
        Theme.FillRound(g, Theme.Panel, r, Theme.S(6));
        Theme.DrawRound(g, Theme.Line, r, Theme.S(6));
        g.SmoothingMode = SmoothingMode.None;
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 1, HeaderH, Width - 2, HeaderH);
        int cy = (HeaderH - Theme.Measure("A", Theme.Title).Height) / 2;
        int x = Theme.Spaced(g, _title.ToUpperInvariant(), Theme.Title, Theme.Ink, Theme.S(10), cy, 0.14, Width - Theme.S(10));
        int rightW = 0;
        if (_chip.Length > 0)
        {
            var sz = Theme.Measure(_chip, Theme.UiTiny);
            rightW = sz.Width + Theme.S(16);
            var chip = new Rectangle(Width - Theme.S(10) - rightW, (HeaderH - Theme.S(20)) / 2, rightW, Theme.S(20));
            ChipBounds = chip;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Theme.DrawRound(g, ChipClicked != null ? Theme.Alpha(Theme.Acc2, 0.7) : Theme.Line, chip, Theme.S(10));
            Theme.Text(g, _chip, Theme.UiTiny, Theme.Mut, chip, TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
        }
        else ChipBounds = Rectangle.Empty;
        if (_crumb.Length > 0)
        {
            int cx = x + Theme.S(10);
            var cr = new Rectangle(cx, 0, Math.Max(0, Width - Theme.S(20) - rightW - cx), HeaderH);
            Theme.Text(g, _crumb, Theme.UiSmall, Theme.Mut, cr);
        }
    }
}

/// <summary>Botao do topo do TimeFlow (.tb do mockup): icone, rotulo opcional e tecla em "kbd".</summary>
public sealed class TfButton : NeonControl
{
    private bool _hover, _down;
    private readonly ToolTip _tip = Theme.MakeToolTip();

    public TfButton(string icon, string text, string kbd, string tip, Color? iconColor = null)
    {
        Icon = icon;
        Text = text;
        Kbd = kbd;
        IconColor = iconColor ?? Theme.Acc2;
        SetStyle(ControlStyles.Selectable, false);
        Cursor = Cursors.Hand;
        Size = new Size(Measure(), Theme.S(32));
        _tip.SetToolTip(this, tip);
        Disposed += (_, _) => _tip.Dispose();
    }

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Icon { get; set; }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Kbd { get; set; }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Color IconColor { get; set; }

    /// <summary>So o icone e a tecla (o texto fica na dica): o topo da janela sem espaco para tudo.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Compact
    {
        get => _compact;
        set
        {
            if (_compact == value) return;
            _compact = value;
            Width = Measure();
            Invalidate();
        }
    }
    private bool _compact, _noKeys;

    /// <summary>O topo nao tira o rotulo deste botao quando falta espaco (so a tecla, no ultimo passo): a saida do A × B
    /// tem de ficar escrita.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool KeepLabel { get; set; }

    /// <summary>Sem a tecla tambem (o ultimo passo quando nem o compacto cabe).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool NoKeys
    {
        get => _noKeys;
        set
        {
            if (_noKeys == value) return;
            _noKeys = value;
            Width = Measure();
            Invalidate();
        }
    }

    public int Measure() => Measure(_compact, _noKeys);

    public int Measure(bool compact, bool noKeys = false)
    {
        int w = Theme.S(18) + Theme.Measure(Icon, Theme.Icon).Width;
        if (Text.Length > 0 && !compact) w += Theme.S(6) + Theme.Measure(Text, Theme.UiSmall).Width;
        if (Kbd.Length > 0 && !noKeys) w += Theme.S(6) + Theme.Measure(Kbd, Theme.Micro).Width + Theme.S(6);
        return w;
    }

    public void SetTip(string tip) => _tip.SetToolTip(this, tip);

    public void SetLabel(string icon, string text)
    {
        Icon = icon;
        Text = text;
        Width = Measure();
        Invalidate();
    }

    protected override void OnEnabledChanged(EventArgs e) { base.OnEnabledChanged(e); Invalidate(); }
    protected override void OnMouseEnter(EventArgs e) { _hover = true; Invalidate(); base.OnMouseEnter(e); }
    protected override void OnMouseLeave(EventArgs e) { _hover = _down = false; Invalidate(); base.OnMouseLeave(e); }
    protected override void OnMouseDown(MouseEventArgs e) { _down = true; Invalidate(); base.OnMouseDown(e); }
    protected override void OnMouseUp(MouseEventArgs e) { _down = false; Invalidate(); base.OnMouseUp(e); }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = new RectangleF(0.5f, 0.5f, Width - 1f, Height - 1f);
        if (_hover && Enabled) Theme.FillRound(g, _down ? Theme.Alpha(Theme.Acc2, 0.24) : Theme.Sel, r, Theme.S(5));
        int x = Theme.S(9), cy = Height / 2;
        var isz = Theme.Measure(Icon, Theme.Icon);
        Theme.Text(g, Icon, Theme.Icon, Enabled ? IconColor : Theme.Dim, x, cy - isz.Height / 2);
        x += isz.Width + Theme.S(6);
        if (Text.Length > 0 && !_compact)
        {
            var tsz = Theme.Measure(Text, Theme.UiSmall);
            Theme.Text(g, Text, Theme.UiSmall, Enabled ? Theme.Ink : Theme.Dim, x, cy - tsz.Height / 2);
            x += tsz.Width + Theme.S(6);
        }
        if (Kbd.Length > 0 && !_noKeys)
        {
            var ksz = Theme.Measure(Kbd, Theme.Micro);
            var kr = new Rectangle(x, cy - ksz.Height / 2 - Theme.S(1), ksz.Width + Theme.S(6), ksz.Height + Theme.S(2));
            Theme.DrawRound(g, Theme.Line, kr, Theme.S(3));
            Theme.Text(g, Kbd, Theme.Micro, Theme.Dim, kr.X + Theme.S(3), kr.Y + Theme.S(1));
        }
    }
}

/// <summary>Topo da janela (#top do mockup): logo, pilula do estado, cartao da gravacao A, botoes de
/// arquivo, transporte e a posicao (FRAME n / bloco / instrucao).</summary>
public sealed class TopStrip : NeonControl
{
    private GraphicsPath? _logo;
    private Rectangle _pill, _card, _cardB, _align, _pos;
    private bool _pillSub = true;
    private readonly List<Control> _buttons = [];
    private readonly Panel _transport = new() { BackColor = Theme.Panel };

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string CardTitle { get; set; } = "sem gravação";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string CardSub { get; set; } = "Abrir gravação… (Ctrl+O)";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string PosBig { get; set; } = "";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string PosSmall { get; set; } = "";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string PillText { get; set; } = "SEM GRAVAÇÃO";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string PillSub { get; set; } = "";
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool HasRecording { get; set; }
    /// <summary>Cartao B (modo Comparar A × B); null = so a gravacao A.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string? CardBTitle { get; set; }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string CardBSub { get; set; } = "";
    /// <summary>Chip "alinhado: funcao" ao lado dos cartoes no modo comparar.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string AlignText { get; set; } = "";

    public event Action? CardAClicked;
    public event Action? CardBClicked;
    public event Action? AlignClicked;

    public Rectangle CardABounds => _card;
    public Rectangle CardBBounds => _cardB;
    public Rectangle AlignBounds => _align;

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (CardBTitle == null) return;
        if (_card.Contains(e.Location)) CardAClicked?.Invoke();
        else if (_cardB.Contains(e.Location)) CardBClicked?.Invoke();
        else if (_align.Contains(e.Location)) AlignClicked?.Invoke();
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        bool on = CardBTitle != null && (_card.Contains(e.Location) || _cardB.Contains(e.Location) || _align.Contains(e.Location));
        Cursor = on ? Cursors.Hand : Cursors.Default;
    }

    public TopStrip(IEnumerable<Control> fileButtons, IEnumerable<Control> transport)
    {
        BackColor = Theme.Bg;
        Height = Theme.S(54);
        foreach (var b in fileButtons) { _buttons.Add(b); Controls.Add(b); }
        foreach (var b in transport) _transport.Controls.Add(b);
        _transport.Paint += (_, e) =>
        {
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            var r = new RectangleF(0.5f, 0.5f, _transport.Width - 1f, _transport.Height - 1f);
            Theme.DrawRound(e.Graphics, Theme.Line, r, Theme.S(8));
        };
        Controls.Add(_transport);
    }

    public void Changed() { PerformLayout(); Invalidate(); }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        int cy = Height / 2;
        // logo: Orbitron Black, TIME em magenta e FLOW em ciano (gradiente do mockup)
        _logo?.Dispose();
        _logo = new GraphicsPath();
        float size = Theme.Sf(22), lx = Theme.S(10), sp = size * 0.14f;
        using (var fmt = StringFormat.GenericTypographic)
            foreach (char ch in "TIMEFLOW")
            {
                using var gp = new GraphicsPath();
                gp.AddString(ch.ToString(), Theme.LogoFamily, (int)FontStyle.Regular, size, new PointF(lx, 0), fmt);
                _logo.AddPath(gp, false);
                lx = Math.Max(lx + size * 0.25f, gp.GetBounds().Right) + sp;    // "I" e estreito
            }
        var lb = _logo.GetBounds();
        using (var m = new Matrix()) { m.Translate(0, cy - (lb.Top + lb.Height / 2)); _logo.Transform(m); }
        int x = (int)lb.Right + Theme.S(16);
        int fullPill = Math.Max(Theme.SpacedWidth(PillText, Theme.TitleSmall, 0.14), 0) + Theme.S(46);
        int cw = Math.Max(Theme.Measure(CardTitle, Theme.UiSmall).Width, Theme.Measure(CardSub, Theme.UiTiny).Width) + Theme.S(24);
        int posW = Math.Max(Theme.S(150), Math.Max(Theme.SpacedWidth(PosBig, Theme.State, 0.06), Theme.Measure(PosSmall, Theme.UiTiny).Width) + Theme.S(8));
        _pos = new Rectangle(Width - posW - Theme.S(6), cy - Theme.S(20), posW, Theme.S(40));
        int TransportWidth(bool compactTransport, bool noKeys = false)
        {
            int tw = Theme.S(6);
            foreach (Control c in _transport.Controls) tw += (c is TfButton t ? t.Measure(compactTransport, noKeys) : c.Width) + Theme.S(2);
            return tw + Theme.S(4);
        }
        // sem espaco (nome longo da gravacao, janela estreita), um passo de cada vez ate caber: botoes de arquivo so com
        // o icone, cartao A com reticencias, pilula sem o subtitulo, transporte so com os icones e, por ultimo, a linha
        // pequena da posicao cortada; no fim, os botoes tambem sem a tecla. A decisao usa as larguras medidas (nao as atuais): o layout nao oscila.
        int level = 0, end = 0, missing = 0;
        for (; level <= 5; level++)
        {
            _pillSub = level < 3;
            bool noKeys = level >= 5;
            int pw = fullPill + (_pillSub ? Theme.Measure(PillSub, Theme.UiTiny).Width : 0);
            _pill = new Rectangle(x, cy - Theme.S(17), pw, Theme.S(34));
            int cardX = _pill.Right + Theme.S(10);
            end = PlaceCards(cardX, cw, cy, level >= 1, noKeys: noKeys);
            missing = end + Theme.S(8) + TransportWidth(level >= 4, noKeys) + Theme.S(12) - _pos.X;
            if (missing > 0 && level >= 2)
            {
                int a = Math.Max(Theme.S(64), cw - missing);
                end = PlaceCards(cardX, a, cy, true, Math.Max(Theme.S(64), CardBWidth() - (missing - (cw - a))), noKeys);
            }
            missing = end + Theme.S(8) + TransportWidth(level >= 4, noKeys) + Theme.S(12) - _pos.X;
            if (missing <= 0) break;
        }
        level = Math.Min(level, 5);
        foreach (var b in _buttons.OfType<TfButton>()) { b.Compact = level >= 1 && !b.KeepLabel; b.NoKeys = level >= 5; }
        foreach (var b in _transport.Controls.OfType<TfButton>()) { b.Compact = level >= 4; b.NoKeys = level >= 5; }
        _transport.Size = new Size(TransportWidth(level >= 4, level >= 5), Theme.S(40));
        _transport.Location = new Point(Math.Max(end + Theme.S(8), _pos.X - Theme.S(12) - _transport.Width), cy - Theme.S(20));
        if (missing > 0) _pos = Rectangle.FromLTRB(Math.Min(_pos.Right, _transport.Right + Theme.S(8)), _pos.Y, _pos.Right, _pos.Bottom);
        int bx = Theme.S(4);
        foreach (Control c in _transport.Controls) { c.Location = new Point(bx, Theme.S(4)); bx += c.Width + Theme.S(2); }
    }

    /// <summary>Cartao A (largura cw), cartao B, alinhamento e botoes (compactos ou nao) a partir de x; devolve onde
    /// terminam.</summary>
    private int CardBWidth() => CardBTitle == null ? 0
        : Math.Max(Theme.Measure(CardBTitle, Theme.UiSmall).Width, Theme.Measure(CardBSub, Theme.UiTiny).Width) + Theme.S(24);

    private int PlaceCards(int x, int cw, int cy, bool compact, int bw = -1, bool noKeys = false)
    {
        _card = new Rectangle(x, cy - Theme.S(20), cw, Theme.S(40));
        x = _card.Right + Theme.S(10);
        if (CardBTitle != null)
        {
            if (bw < 0) bw = CardBWidth();
            _cardB = new Rectangle(x, cy - Theme.S(20), bw, Theme.S(40));
            x = _cardB.Right + Theme.S(8);
            int aw = Theme.Measure(AlignText, Theme.UiTiny).Width + Theme.S(18);
            _align = new Rectangle(x, cy - Theme.S(11), aw, Theme.S(22));
            x = _align.Right + Theme.S(10);
        }
        else _cardB = _align = Rectangle.Empty;
        foreach (var b in _buttons)
        {
            if (b.Tag is "hidden") continue;
            b.Location = new Point(x, cy - b.Height / 2);
            x += (b is TfButton t ? t.Measure(compact && !t.KeepLabel, noKeys) : b.Width) + Theme.S(4);
        }
        return x;
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Bg);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        if (_logo != null && !Theme.Neon)
        {
            using var ink = new SolidBrush(Theme.Ink);
            g.FillPath(ink, _logo);
        }
        else if (_logo != null)
        {
            var lb = _logo.GetBounds();
            for (int w = 8; w >= 2; w -= 2)
            {
                using var pen = new Pen(Theme.Alpha(Theme.Acc, 0.06), Theme.Sf(w)) { LineJoin = LineJoin.Round };
                g.DrawPath(pen, _logo);
            }
            using var lg = new LinearGradientBrush(new RectangleF(lb.X - 1, lb.Y, lb.Width + 2, lb.Height), Color.White, Color.White, 0f)
            {
                InterpolationColors = new ColorBlend
                {
                    Colors = [Theme.Acc, Theme.Rgb(0xff9bd2), Theme.Acc2, Theme.Acc2],
                    Positions = [0f, 0.48f, 0.52f, 1f],
                },
            };
            g.FillPath(lg, _logo);
        }
        // pilula
        Theme.DrawRound(g, Theme.Line, _pill, Theme.S(17));
        int dx = _pill.X + Theme.S(12), cy = _pill.Y + _pill.Height / 2;
        var dot = new RectangleF(dx, cy - Theme.S(4.5), Theme.S(9), Theme.S(9));
        Color dc = HasRecording ? Theme.Err : Theme.Dim;
        if (HasRecording) Theme.Glow(g, dc, dot, Theme.S(5), Theme.S(4), 0.5);
        using (var b = new SolidBrush(dc)) g.FillEllipse(b, dot);
        int tx = Theme.Spaced(g, PillText, Theme.TitleSmall, Theme.Ink, dx + Theme.S(16), cy - Theme.Measure("A", Theme.TitleSmall).Height / 2, 0.14);
        if (_pillSub) Theme.Text(g, PillSub, Theme.UiTiny, Theme.Mut, tx + Theme.S(8), cy - Theme.Measure("A", Theme.UiTiny).Height / 2);
        // cartao A
        Theme.FillRound(g, Theme.Panel, _card, Theme.S(6));
        Theme.DrawRound(g, Theme.Line, _card, Theme.S(6));
        using (var b = new SolidBrush(Theme.Acc2)) g.FillRectangle(b, _card.X + 1, _card.Y + Theme.S(4), Theme.S(3), _card.Height - Theme.S(8));
        const TextFormatFlags Clip = TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix | TextFormatFlags.SingleLine;
        int textW = _card.Width - Theme.S(16);
        Theme.Text(g, CardTitle, Theme.UiSmall, Theme.Ink, new Rectangle(_card.X + Theme.S(12), _card.Y + Theme.S(5), textW, Theme.Measure("Ag", Theme.UiSmall).Height + 2), Clip);
        Theme.Text(g, CardSub, Theme.UiTiny, Theme.Dim, new Rectangle(_card.X + Theme.S(12), _card.Y + Theme.S(22), textW, Theme.Measure("Ag", Theme.UiTiny).Height + 2), Clip);
        if (CardBTitle != null)
        {
            Theme.FillRound(g, Theme.Panel, _cardB, Theme.S(6));
            Theme.DrawRound(g, Theme.Line, _cardB, Theme.S(6));
            using (var b = new SolidBrush(Theme.Acc)) g.FillRectangle(b, _cardB.X + 1, _cardB.Y + Theme.S(4), Theme.S(3), _cardB.Height - Theme.S(8));
            int textB = _cardB.Width - Theme.S(16);
            Theme.Text(g, CardBTitle, Theme.UiSmall, Theme.Ink, new Rectangle(_cardB.X + Theme.S(12), _cardB.Y + Theme.S(5), textB, Theme.Measure("Ag", Theme.UiSmall).Height + 2), Clip);
            Theme.Text(g, CardBSub, Theme.UiTiny, Theme.Dim, new Rectangle(_cardB.X + Theme.S(12), _cardB.Y + Theme.S(22), textB, Theme.Measure("Ag", Theme.UiTiny).Height + 2), Clip);
            Theme.DrawRound(g, Theme.Alpha(Theme.Acc2, 0.7), _align, Theme.S(11));
            Theme.Text(g, AlignText, Theme.UiTiny, Theme.Mut, _align, TextFormatFlags.VerticalCenter | TextFormatFlags.HorizontalCenter);
        }
        // posicao
        var bsz = Theme.SpacedWidth(PosBig, Theme.State, 0.06);
        Theme.Spaced(g, PosBig, Theme.State, Theme.Ink, _pos.Right - bsz, _pos.Y + Theme.S(3), 0.06);
        var ssz = Theme.Measure(PosSmall, Theme.UiTiny);
        if (ssz.Width <= _pos.Width) Theme.Text(g, PosSmall, Theme.UiTiny, Theme.Mut, _pos.Right - ssz.Width, _pos.Y + Theme.S(23));
        else Theme.Text(g, PosSmall, Theme.UiTiny, Theme.Mut, new Rectangle(_pos.X, _pos.Y + Theme.S(23), _pos.Width, ssz.Height + 2),
            TextFormatFlags.EndEllipsis | TextFormatFlags.NoPrefix | TextFormatFlags.SingleLine);
    }
}
