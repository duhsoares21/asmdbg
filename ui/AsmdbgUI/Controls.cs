using System.ComponentModel;
using System.Drawing.Drawing2D;

namespace AsmdbgUI;

/// <summary>Base dos controles pintados: buffer duplo, fundo --panel.</summary>
public class NeonControl : Control
{
    public NeonControl()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint |
                 ControlStyles.ResizeRedraw | ControlStyles.SupportsTransparentBackColor, true);
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        // cursor proprio: sem isso o controle herda o do pai (ex.: o de redimensionar da moldura)
        Cursor = Cursors.Default;
    }
}

/// <summary>Barra de rolagem fina (::-webkit-scrollbar do mockup), mesma semantica de ScrollBar.</summary>
public sealed class NeonScrollBar : NeonControl
{
    private int _min, _max, _large = 1, _value;
    private bool _drag, _hover;
    private int _dragOffset;

    public NeonScrollBar(bool vertical)
    {
        Vertical = vertical;
        SetStyle(ControlStyles.Selectable, false);
        if (vertical) Width = Theme.S(10); else Height = Theme.S(10);
    }

    public bool Vertical { get; }
    public event EventHandler? Scroll;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Minimum { get => _min; set { _min = value; Clamp(); Invalidate(); } }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Maximum { get => _max; set { _max = value; Clamp(); Invalidate(); } }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int LargeChange { get => _large; set { _large = Math.Max(1, value); Clamp(); Invalidate(); } }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int Value { get => _value; set { int v = Math.Clamp(value, _min, MaxValue); if (v != _value) { _value = v; Invalidate(); } } }

    /// <summary>Maior Value valido (como no ScrollBar: Maximum - LargeChange + 1).</summary>
    public int MaxValue => Math.Max(_min, _max - _large + 1);

    private void Clamp() => _value = Math.Clamp(_value, _min, MaxValue);

    private Rectangle Track => Vertical ? new Rectangle(0, Theme.S(2), Width, Height - Theme.S(4)) : new Rectangle(Theme.S(2), 0, Width - Theme.S(4), Height);

    private Rectangle Thumb()
    {
        var t = Track;
        int len = Vertical ? t.Height : t.Width;
        int range = _max - _min + 1;
        if (range <= _large || len <= 0) return Rectangle.Empty;
        int size = Math.Max(Theme.S(24), len * _large / range);
        int span = MaxValue - _min;
        int pos = span <= 0 ? 0 : (int)((long)(len - size) * (_value - _min) / span);
        return Vertical ? new Rectangle(t.X, t.Y + pos, t.Width, size) : new Rectangle(t.X + pos, t.Y, size, t.Height);
    }

    private void SetFromPixel(int pixel)
    {
        var t = Track;
        var th = Thumb();
        int len = (Vertical ? t.Height : t.Width) - (Vertical ? th.Height : th.Width);
        if (len <= 0) return;
        int start = Vertical ? t.Y : t.X;
        int v = _min + (int)Math.Round((double)(pixel - start) * (MaxValue - _min) / len);
        Change(v);
    }

    private void Change(int v)
    {
        int old = _value;
        Value = v;
        if (_value != old) Scroll?.Invoke(this, EventArgs.Empty);
    }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        var th = Thumb();
        if (th.IsEmpty) return;
        if (th.Contains(e.Location))
        {
            _drag = true;
            _dragOffset = Vertical ? e.Y - th.Y : e.X - th.X;
            Capture = true;
        }
        else
        {
            bool before = Vertical ? e.Y < th.Y : e.X < th.X;
            Change(_value + (before ? -_large : _large));
        }
        Invalidate();
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (_drag) SetFromPixel((Vertical ? e.Y : e.X) - _dragOffset);
        bool h = Thumb().Contains(e.Location);
        if (h != _hover) { _hover = h; Invalidate(); }
    }

    protected override void OnMouseUp(MouseEventArgs e) { _drag = false; Capture = false; Invalidate(); }
    protected override void OnMouseLeave(EventArgs e) { _hover = false; Invalidate(); base.OnMouseLeave(e); }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(BackColor);
        var th = Thumb();
        if (th.IsEmpty) return;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = Rectangle.Inflate(th, -Theme.S(2), -Theme.S(2));
        Theme.FillRound(g, _drag || _hover ? Theme.Dim : Theme.Line, r, Theme.S(4));
    }
}

/// <summary>Painel do mockup (.pane): cantos arredondados, borda --line, cabecalho .ph opcional.</summary>
public class Pane : Panel
{
    private string _title = "", _note = "";
    private bool _header = true;

    public Pane()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint |
                 ControlStyles.ResizeRedraw | ControlStyles.SupportsTransparentBackColor, true);
        BackColor = Color.Transparent;
        Cursor = Cursors.Default; // nao herdar o de redimensionar da moldura
        UpdatePadding();
    }

    public static int HeaderH => Theme.S(28);

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Title { get => _title; set { _title = value; Invalidate(new Rectangle(0, 0, Width, HeaderH)); } }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Note { get => _note; set { if (_note != value) { _note = value; Invalidate(new Rectangle(0, 0, Width, HeaderH)); } } }
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Header { get => _header; set { _header = value; UpdatePadding(); Invalidate(); } }

    private void UpdatePadding()
    {
        int p = Theme.S(2);
        Padding = new Padding(p, _header ? HeaderH + 1 : p, p, p);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        var r = new RectangleF(0.5f, 0.5f, Width - 1f, Height - 1f);
        float rad = Theme.S(6);
        Theme.FillRound(g, Theme.Panel, r, rad);
        Theme.DrawRound(g, Theme.Line, r, rad);
        if (!_header) return;
        g.SmoothingMode = SmoothingMode.None;
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 1, HeaderH, Width - 2, HeaderH);
        int cy = (HeaderH - Theme.Measure("A", Theme.Title).Height) / 2;
        int right = Theme.Spaced(g, _title.ToUpperInvariant(), Theme.Title, Theme.Ink, Theme.S(10), cy, 0.16, Width - Theme.S(10));
        if (_note.Length > 0)
        {
            string note = _note.ToUpperInvariant();
            int nw = Theme.SpacedWidth(note, Theme.UiTiny, 0.08);
            int x = Math.Max(right + Theme.S(12), Width - Theme.S(10) - nw);
            int ny = (HeaderH - Theme.Measure("A", Theme.UiTiny).Height) / 2;
            Theme.Spaced(g, note, Theme.UiTiny, Theme.Mut, x, ny, 0.08, Width - Theme.S(10));
        }
    }
}

/// <summary>Aba (.tab) com contador opcional (.cnt).</summary>
public sealed class TabItem
{
    public TabItem(string text, Control content) { Text = text; Content = content; }
    public string Text { get; set; }
    public string? Badge { get; set; }
    public Color BadgeColor { get; set; } = Theme.Acc;
    public string? Tip { get; set; }
    public Control Content { get; }
    internal Rectangle Bounds;
}

/// <summary>Quais abas o menu de contexto fecha, a partir da aba clicada.</summary>
public enum TabCloseKind { This, Others, Right, Left, All }

/// <summary>Faixa de abas pintada (.tabs) com o conteudo da aba ativa embaixo.</summary>
public sealed class NeonTabs : NeonControl
{
    private readonly List<TabItem> _items = [];
    private TabItem? _selected;
    private int _hover = -1;
    private int _hoverClose = -1;
    private bool _closable;
    private string _note = "";
    private bool _scanning;
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private string? _tipText;

    public NeonTabs()
    {
        Theme.OnTick(OnTick);
        Disposed += (_, _) => Theme.OffTick(OnTick);
    }

    public static int HeaderH => Theme.S(30);
    public IReadOnlyList<TabItem> Items => _items;
    public TabItem? Selected => _selected;
    public event Action? SelectedChanged;

    /// <summary>Pedido de fechar abas (X, clique do meio ou menu); quem usa decide e chama Remove.</summary>
    public event Action<IReadOnlyList<TabItem>>? CloseRequested;

    /// <summary>Abas com X, clique do meio fecha e menu de contexto Fechar/Fechar outras/... .</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Closable { get => _closable; set { _closable = value; Invalidate(); } }

    /// <summary>Abas atingidas por cada opcao do menu, na ordem da faixa.</summary>
    public IReadOnlyList<TabItem> CloseSet(TabItem target, TabCloseKind kind)
    {
        int idx = _items.IndexOf(target);
        if (idx < 0) return [];
        return kind switch
        {
            TabCloseKind.This => [target],
            TabCloseKind.Others => _items.Where(it => it != target).ToList(),
            TabCloseKind.Right => _items.Skip(idx + 1).ToList(),
            TabCloseKind.Left => _items.Take(idx).ToList(),
            _ => _items.ToList(),
        };
    }

    /// <summary>Retangulo do X da aba (vazio sem Closable).</summary>
    public Rectangle CloseBounds(TabItem it)
    {
        if (!_closable) return Rectangle.Empty;
        LayoutTabs();
        int sz = Theme.S(16);
        var r = it.Bounds;
        return new Rectangle(r.Right - Theme.S(6) - sz, r.Y + (r.Height - sz) / 2, sz, sz);
    }

    /// <summary>Area da aba na faixa (calculada sem pintar).</summary>
    public Rectangle TabBounds(TabItem it) { LayoutTabs(); return it.Bounds; }

    private int CloseW => _closable ? Theme.S(20) : 0;

    /// <summary>Espaco lateral do texto de cada aba em px do mockup (padrao 11; faixas estreitas usam menos).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int TabPadding { get; set; } = 11;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Note { get => _note; set { if (_note != value) { _note = value; Invalidate(new Rectangle(0, 0, Width, HeaderH)); } } }

    /// <summary>Barra de varredura (.scanbar) enquanto a analise roda.</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Scanning { get => _scanning; set { _scanning = value; Invalidate(new Rectangle(0, 0, Width, HeaderH)); } }

    public TabItem Add(string text, Control content)
    {
        var item = new TabItem(text, content);
        content.Visible = false;
        Controls.Add(content);
        _items.Add(item);
        PerformLayout();
        if (_selected == null) Select(item);
        Invalidate();
        return item;
    }

    public void Remove(TabItem item)
    {
        int idx = _items.IndexOf(item);
        if (idx < 0) return;
        _items.RemoveAt(idx);
        Controls.Remove(item.Content);
        if (_selected == item)
        {
            _selected = null;
            if (_items.Count > 0) Select(_items[Math.Min(idx, _items.Count - 1)]);
            else SelectedChanged?.Invoke();
        }
        Invalidate();
    }

    public void Select(TabItem item)
    {
        if (_selected == item) return;
        _selected = item;
        foreach (var it in _items) it.Content.Visible = it == item;
        PerformLayout();
        Invalidate();
        SelectedChanged?.Invoke();
    }

    public void Refresh(TabItem _) => Invalidate(new Rectangle(0, 0, Width, HeaderH));

    protected override void OnLayout(LayoutEventArgs levent)
    {
        var r = new Rectangle(0, HeaderH, Width, Math.Max(0, Height - HeaderH));
        foreach (var it in _items) it.Content.Bounds = r;
    }

    private void OnTick()
    {
        if (_scanning && Visible) Invalidate(new Rectangle(0, HeaderH - Theme.S(3), Width, Theme.S(4)));
    }

    private void LayoutTabs()
    {
        int padX = Theme.S(TabPadding), gap = Theme.S(2), x = Theme.S(6);
        int noteW = _note.Length > 0 ? Theme.SpacedWidth(_note.ToUpperInvariant(), Theme.UiTiny, 0.08) + Theme.S(20) : 0;
        int avail = Width - x - Theme.S(6) - noteW;
        var natural = _items.Select(it => Theme.Measure(it.Text, Theme.UiSmall).Width + 2 * padX + BadgeWidth(it) + CloseW).ToArray();
        int room = avail - gap * Math.Max(0, _items.Count - 1);
        // sem espaco: corta primeiro as abas mais largas (teto comum), as curtas ficam inteiras
        int cap = natural.Length == 0 ? 0 : natural.Max();
        if (natural.Sum() > room && natural.Length > 0)
        {
            int lo = Theme.S(28) + CloseW, hi = cap;
            while (lo < hi)
            {
                int mid = (lo + hi + 1) / 2;
                if (natural.Sum(w => Math.Min(w, mid)) <= room) lo = mid; else hi = mid - 1;
            }
            cap = lo;
        }
        int h = Theme.S(26);
        for (int i = 0; i < _items.Count; i++)
        {
            int w = Math.Min(natural[i], cap);
            _items[i].Bounds = new Rectangle(x, HeaderH - h, w, h);
            x += w + gap;
        }
    }

    private static int BadgeWidth(TabItem it) =>
        string.IsNullOrEmpty(it.Badge) ? 0 : Theme.Measure(it.Badge, Theme.Badge).Width + Theme.S(10) + Theme.S(6);

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        LayoutTabs();
        g.SmoothingMode = SmoothingMode.AntiAlias;
        for (int i = 0; i < _items.Count; i++)
        {
            var it = _items[i];
            var r = it.Bounds;
            bool sel = it == _selected;
            if (sel)
            {
                using var p = TopRound(r, Theme.S(5));
                using (var b = new SolidBrush(Theme.Panel2)) g.FillPath(b, p);
                using var acc = new SolidBrush(Theme.Acc);
                g.FillRectangle(acc, r.X + Theme.S(2), r.Y, r.Width - Theme.S(4), Theme.S(2));
            }
            else if (i == _hover)
            {
                using var p = TopRound(r, Theme.S(5));
                using var b = new SolidBrush(Theme.Sel);
                g.FillPath(b, p);
            }
            int bw = BadgeWidth(it);
            var tr = new Rectangle(r.X + Theme.S(TabPadding), r.Y, r.Width - Theme.S(2 * TabPadding) - bw - CloseW, r.Height);
            Theme.Text(g, it.Text, Theme.UiSmall, sel ? Theme.Ink : Theme.Mut, tr);
            if (bw > 0)
            {
                int tw = Math.Min(tr.Width, Theme.Measure(it.Text, Theme.UiSmall).Width);
                var br = new Rectangle(tr.X + tw + Theme.S(6), r.Y + (r.Height - Theme.S(15)) / 2, bw - Theme.S(6), Theme.S(15));
                Theme.FillRound(g, it.BadgeColor, br, Theme.S(7.5));
                Theme.Text(g, it.Badge!, Theme.Badge, Theme.Bg, br, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            }
            if (_closable) PaintClose(g, CloseBounds(it), i == _hoverClose, sel || i == _hover);
        }
        g.SmoothingMode = SmoothingMode.None;
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 0, HeaderH - 1, Width, HeaderH - 1);
        if (_note.Length > 0)
        {
            string note = _note.ToUpperInvariant();
            int nw = Theme.SpacedWidth(note, Theme.UiTiny, 0.08);
            int ny = (HeaderH - Theme.Measure("A", Theme.UiTiny).Height) / 2;
            Theme.Spaced(g, note, Theme.UiTiny, Theme.Mut, Math.Max(Theme.S(6), Width - Theme.S(10) - nw), ny, 0.08, Width - Theme.S(6));
        }
        if (_scanning)
        {
            double t = Theme.Motion ? Theme.Time % 0.9 / 0.9 : 0.5;
            int bw = Width * 30 / 100;
            int x = (int)(-bw + t * (Width + bw));
            var br = new Rectangle(x, HeaderH - Theme.S(2), Math.Max(2, bw), Theme.S(2));
            using var lg = new LinearGradientBrush(br, Color.Transparent, Color.Transparent, 0f)
            {
                InterpolationColors = new ColorBlend
                {
                    Colors = [Color.Transparent, Theme.Acc2, Theme.Acc, Color.Transparent],
                    Positions = [0f, 0.35f, 0.7f, 1f],
                },
            };
            g.FillRectangle(lg, br);
        }
    }

    internal static GraphicsPath TopRound(Rectangle r, int radius)
    {
        var p = new GraphicsPath();
        int d = radius * 2;
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
        p.AddLine(r.Right, r.Bottom, r.X, r.Bottom);
        p.CloseFigure();
        return p;
    }

    private static void PaintClose(Graphics g, Rectangle r, bool hot, bool lit)
    {
        if (hot)
        {
            using var b = new SolidBrush(Theme.Alpha(Theme.Acc, 0.22));
            g.FillEllipse(b, r);
        }
        int k = Theme.S(4);
        var c = new Point(r.X + r.Width / 2, r.Y + r.Height / 2);
        using var pen = new Pen(hot ? Theme.Acc : lit ? Theme.Ink : Theme.Mut, Math.Max(1f, Theme.S(1.4)));
        g.DrawLine(pen, c.X - k, c.Y - k, c.X + k, c.Y + k);
        g.DrawLine(pen, c.X - k, c.Y + k, c.X + k, c.Y - k);
    }

    private int HitTab(Point p)
    {
        LayoutTabs();
        for (int i = 0; i < _items.Count; i++) if (_items[i].Bounds.Contains(p)) return i;
        return -1;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        int h = e.Y < HeaderH ? HitTab(e.Location) : -1;
        int hc = h >= 0 && CloseBounds(_items[h]).Contains(e.Location) ? h : -1;
        if (h != _hover || hc != _hoverClose) { _hover = h; _hoverClose = hc; Invalidate(new Rectangle(0, 0, Width, HeaderH)); }
        string? tip = hc >= 0 ? "Fechar (clique do meio na aba também fecha)" : h >= 0 ? (_items[h].Tip ?? _items[h].Text) : null;
        if (tip != _tipText) { _tipText = tip; _tip.SetToolTip(this, tip); }
    }

    protected override void OnMouseLeave(EventArgs e) { _hover = -1; _hoverClose = -1; Invalidate(new Rectangle(0, 0, Width, HeaderH)); base.OnMouseLeave(e); }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        int h = HitTab(e.Location);
        if (h < 0) return;
        var it = _items[h];
        if (!_closable) { if (e.Button == MouseButtons.Left) Select(it); return; }
        switch (e.Button)
        {
            case MouseButtons.Middle:
                RequestClose([it]);
                break;
            case MouseButtons.Left when CloseBounds(it).Contains(e.Location):
                RequestClose([it]);
                break;
            case MouseButtons.Left:
                Select(it);
                break;
            case MouseButtons.Right:
                ShowCloseMenu(it, e.Location);
                break;
        }
    }

    private void RequestClose(IReadOnlyList<TabItem> items)
    {
        if (items.Count == 0) return;
        _hover = _hoverClose = -1;
        CloseRequested?.Invoke(items);
    }

    /// <summary>Opcoes do menu de contexto (texto, tipo); usado pelo menu e pelos testes.</summary>
    public static readonly (string Text, TabCloseKind Kind)[] CloseMenuItems =
    [
        ("Fechar esta aba", TabCloseKind.This),
        ("Fechar outras abas", TabCloseKind.Others),
        ("Fechar abas à direita", TabCloseKind.Right),
        ("Fechar abas à esquerda", TabCloseKind.Left),
        ("Fechar todas as abas", TabCloseKind.All),
    ];

    /// <summary>Monta o menu da aba (opcoes sem aba para fechar ficam desabilitadas).</summary>
    public ContextMenuStrip BuildCloseMenu(TabItem it)
    {
        var menu = Theme.MakeMenu();
        foreach (var (text, kind) in CloseMenuItems)
        {
            var set = CloseSet(it, kind);
            var mi = new ToolStripMenuItem(text) { Enabled = set.Count > 0 };
            if (kind == TabCloseKind.This) mi.ShortcutKeyDisplayString = "clique do meio";
            mi.Click += (_, _) => RequestClose(CloseSet(it, kind));
            menu.Items.Add(mi);
            if (kind == TabCloseKind.This) menu.Items.Add(new ToolStripSeparator());
        }
        return menu;
    }

    private void ShowCloseMenu(TabItem it, Point at)
    {
        var menu = BuildCloseMenu(it);
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(this, at);
    }
}

/// <summary>Botao pequeno (.btn) para barras dentro das abas.</summary>
public sealed class NeonButton : NeonControl
{
    private bool _hover, _down;

    public NeonButton(string icon, string text)
    {
        Icon = icon;
        Text = text;
        SetStyle(ControlStyles.Selectable, false);
        Size = new Size(Measure(), Theme.S(28));
        Margin = new Padding(Theme.S(3));
        Cursor = Cursors.Hand;
    }

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Icon { get; set; }

    private bool _active;

    /// <summary>Botao de alternancia ligado (ex.: "Aa" = diferenciar maiusculas).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Active { get => _active; set { _active = value; Invalidate(); } }

    /// <summary>Troca o icone e o texto e ajusta a largura.</summary>
    public void SetLabel(string icon, string text)
    {
        Icon = icon;
        Text = text;
        Width = Measure();
        Invalidate();
    }

    private int Measure() => Theme.S(20) + (Icon.Length > 0 ? Theme.Measure(Icon, Theme.Icon).Width + Theme.S(6) : 0) + Theme.Measure(Text, Theme.UiSmall).Width;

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
        Theme.FillRound(g, _down ? Theme.Mix(Theme.Panel2, Theme.Acc2, 0.2f) : _hover && Enabled ? Theme.Mix(Theme.Panel2, Theme.Acc2, 0.12f) : Theme.Panel2, r, Theme.S(5));
        if (_active) Theme.FillRound(g, Theme.Alpha(Theme.Acc2, 0.16), r, Theme.S(5));
        Theme.DrawRound(g, _active ? Theme.Acc2 : Theme.Line, r, Theme.S(5));
        int x = Theme.S(10);
        int cy = Height / 2;
        if (Icon.Length > 0)
        {
            var isz = Theme.Measure(Icon, Theme.Icon);
            Theme.Text(g, Icon, Theme.Icon, Enabled ? Theme.Acc2 : Theme.Dim, x, cy - isz.Height / 2);
            x += isz.Width + Theme.S(6);
        }
        var tsz = Theme.Measure(Text, Theme.UiSmall);
        Theme.Text(g, Text, Theme.UiSmall, !Enabled ? Theme.Dim : _active ? Theme.Acc2 : Theme.Ink, x, cy - tsz.Height / 2);
    }
}

/// <summary>Dois paineis lado a lado com divisor arrastavel (lista de achados | detalhe).</summary>
public sealed class SideBySide : NeonControl
{
    private readonly Control _left, _right;
    private int _rightW;
    private bool _drag;
    private readonly string _key;

    public SideBySide(Control left, Control right, int rightWidth, string key)
    {
        _left = left;
        _right = right;
        _key = key;
        _rightW = Theme.S(Theme.LayoutValue(key, rightWidth));
        Controls.Add(left);
        Controls.Add(right);
    }

    private int SplitX => Math.Clamp(Width - _rightW, Theme.S(200), Math.Max(Theme.S(200), Width - Theme.S(160)));

    protected override void OnLayout(LayoutEventArgs levent)
    {
        if (_left == null || _right == null) return; // chamado pelo construtor base
        int x = SplitX;
        int g = Theme.S(3);
        _left.Bounds = new Rectangle(0, 0, x - g, Height);
        _right.Bounds = new Rectangle(x + g, 0, Math.Max(0, Width - x - g), Height);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        using var pen = new Pen(Theme.Line);
        e.Graphics.DrawLine(pen, SplitX, 0, SplitX, Height);
    }

    // o divisor e a coluna de 1 px entre os paineis; os 3 px vizinhos de cada lado tambem pegam o arraste
    protected override void OnMouseMove(MouseEventArgs e)
    {
        if (_drag)
        {
            _rightW = Math.Clamp(Width - e.X, Theme.S(160), Math.Max(Theme.S(160), Width - Theme.S(200)));
            PerformLayout();
            Invalidate();
        }
        Cursor = Math.Abs(e.X - SplitX) <= Theme.S(3) || _drag ? Cursors.VSplit : Cursors.Default;
    }

    protected override void OnMouseDown(MouseEventArgs e) { if (Math.Abs(e.X - SplitX) <= Theme.S(3)) { _drag = true; Capture = true; } }

    protected override void OnMouseLeave(EventArgs e)
    {
        if (!_drag) Cursor = Cursors.Default;
        base.OnMouseLeave(e);
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        if (!_drag) return;
        _drag = false;
        Capture = false;
        Cursor = Math.Abs(e.X - SplitX) <= Theme.S(3) ? Cursors.VSplit : Cursors.Default;
        Theme.SetLayoutValue(_key, (int)Math.Round(_rightW / Theme.Scale));
        Theme.SaveSettings();
    }
}
