using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Globalization;

namespace AsmdbgUI;

/// <summary>Base com rolagem vertical por pixel (conteudo pintado maior que o controle).</summary>
public abstract class ScrollPainted : NeonControl
{
    protected readonly NeonScrollBar VBar = new(true) { Dock = DockStyle.Right, Visible = false };

    protected ScrollPainted()
    {
        Controls.Add(VBar);
        VBar.Scroll += (_, _) => Invalidate();
    }

    protected int ScrollY => VBar.Value;
    protected int ContentWidth => Width - (VBar.Visible ? VBar.Width : 0);

    protected void SetContentHeight(int h)
    {
        VBar.Minimum = 0;
        VBar.LargeChange = Math.Max(1, Height);
        VBar.Maximum = Math.Max(0, h);
        bool vis = h > Height;
        if (VBar.Visible != vis) { VBar.Visible = vis; Invalidate(); }
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        VBar.Value -= Math.Sign(e.Delta) * Theme.S(60);
        Invalidate();
    }
}

/// <summary>Registradores em blocos de 2 colunas (direcao Vetor), flags, XMM e anel RSP mod 16.</summary>
public sealed class RegisterView : ScrollPainted
{
    public sealed record Reg(string Name, long Value, string Extra, bool Changed);
    public sealed record Xmm(string Name, double[] Floats, bool Changed);

    private List<Reg> _regs = [];
    private List<Xmm> _xmm = [];
    private long _eflags, _prevEflags;
    private bool _hasFlags, _misaligned, _empty = true;
    private long? _rsp;
    private double _changedAt = -10;
    private int _contentH;

    public RegisterView()
    {
        Theme.OnTick(OnTick);
        Disposed += (_, _) => Theme.OffTick(OnTick);
    }

    public void SetState(List<Reg> regs, List<Xmm> xmm, long? eflags, long? prevEflags, long? rsp, bool misaligned)
    {
        _regs = regs;
        _xmm = xmm;
        _hasFlags = eflags != null;
        _eflags = eflags ?? 0;
        _prevEflags = prevEflags ?? _eflags;
        _rsp = rsp;
        _misaligned = misaligned;
        _empty = false;
        if (regs.Any(r => r.Changed) || xmm.Any(x => x.Changed)) _changedAt = Theme.Time;
        Invalidate();
    }

    private void OnTick()
    {
        if (Visible && Theme.Time - _changedAt < 1.25) Invalidate();
    }

    /// <summary>Sem processo: volta ao aviso "F5 para executar".</summary>
    public void Clear()
    {
        _empty = true;
        _regs = [];
        _xmm = [];
        _rsp = null;
        Invalidate();
    }

    private static int TileH => Theme.S(42);

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        int pad = Theme.S(8), gap = Theme.S(5);
        int w = ContentWidth - 2 * pad;
        int y = pad - ScrollY;
        if (_empty)
        {
            Theme.Text(g, "sem processo — F5 para executar", Theme.UiSmall, Theme.Dim, new Rectangle(0, pad, ContentWidth, Theme.S(40)), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            SetContentHeight(0);
            return;
        }
        double flash = Theme.Motion ? Math.Max(0, 1 - (Theme.Time - _changedAt) / 1.1) : 0;
        int col = 0;
        int half = (w - gap) / 2;
        foreach (var r in _regs)
        {
            bool wide = r.Name is "rip" or "eflags";
            if (wide && col == 1) { col = 0; y += TileH + gap; }
            var rect = new Rectangle(pad + (wide ? 0 : col * (half + gap)), y, wide ? w : half, TileH);
            DrawTile(g, rect, r.Name, HexParts(r.Value, r.Name == "eflags" ? 8 : 16), r.Extra, r.Changed, r.Name == "rsp", flash);
            if (wide || col == 1) { col = 0; y += TileH + gap; }
            else col = 1;
        }
        if (col == 1) y += TileH + gap;
        // flags
        if (_hasFlags)
        {
            y += Theme.S(3);
            int x = pad + Theme.S(2);
            foreach (var (name, bit) in Flags)
            {
                bool on = ((_eflags >> bit) & 1) != 0, was = ((_prevEflags >> bit) & 1) != 0;
                int fw = Math.Max(Theme.S(30), Theme.Measure(name, Theme.Badge).Width + Theme.S(8));
                if (x + fw > pad + w) { x = pad + Theme.S(2); y += Theme.S(22); }
                var fr = new Rectangle(x, y, fw, Theme.S(18));
                if (on) Theme.FillRound(g, on != was ? Theme.Hot : Theme.Acc2, fr, Theme.S(3));
                else Theme.DrawRound(g, Theme.Line, fr, Theme.S(3));
                Theme.Text(g, name, Theme.Badge, on ? Theme.Bg : Theme.Dim, fr, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                x += fw + Theme.S(4);
            }
            y += Theme.S(18) + Theme.S(10);
        }
        // xmm (float)
        if (_xmm.Count > 0)
        {
            using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 0, y, ContentWidth, y);
            y += Theme.S(8);
            foreach (var x in _xmm)
            {
                string v = "[" + string.Join(", ", x.Floats.Select(f => f.ToString("G7", CultureInfo.InvariantCulture))) + "]";
                DrawTile(g, new Rectangle(pad, y, w, TileH), x.Name, [("", Theme.Ink), (v, Theme.Ink)], "float", x.Changed, false, flash);
                y += TileH + gap;
            }
            y += Theme.S(3);
        }
        // anel RSP mod 16
        if (_rsp is long rsp)
        {
            using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, 0, y, ContentWidth, y);
            y += Theme.S(8);
            DrawAlign(g, new Rectangle(pad + Theme.S(2), y, w, Theme.S(62)), (int)(rsp & 15));
            y += Theme.S(62) + Theme.S(8);
        }
        _contentH = y + ScrollY;
        SetContentHeight(_contentH);
    }

    private static readonly (string, int)[] Flags = [("CF", 0), ("PF", 2), ("AF", 4), ("ZF", 6), ("SF", 7), ("TF", 8), ("IF", 9), ("DF", 10), ("OF", 11)];

    /// <summary>"0x" + zeros a esquerda em --dim + digitos significativos.</summary>
    private static (string, Color)[] HexParts(long v, int width)
    {
        string h = v.ToString("x" + width, CultureInfo.InvariantCulture);
        int k = 0;
        while (k < h.Length - 1 && h[k] == '0') k++;
        return [("0x", Theme.Ink), (h[..k], Theme.Dim), (h[k..], Theme.Ink)];
    }

    private void DrawTile(Graphics g, Rectangle r, string name, (string Text, Color Color)[] value, string extra, bool changed, bool isRsp, double flash)
    {
        var rf = new RectangleF(r.X + 0.5f, r.Y + 0.5f, r.Width - 1, r.Height - 1);
        float rad = Theme.S(6);
        if (changed) Theme.Glow(g, Theme.Hot, rf, rad, Theme.S(4), 0.25);
        Theme.FillRound(g, isRsp ? Theme.Alpha(Theme.Acc2, 0.07) : Color.FromArgb(4, 255, 255, 255), rf, rad);
        if (changed && flash > 0) Theme.FillRound(g, Theme.Alpha(Theme.Hot, 0.45 * flash), rf, rad);
        if (changed) Theme.InnerGlow(g, Theme.Hot, rf, rad, Theme.S(10), 0.35);
        Theme.DrawRound(g, changed ? Theme.Hot : isRsp ? Theme.Alpha(Theme.Acc2, 0.55) : Theme.Line, rf, rad);
        int x = r.X + Theme.S(9), y = r.Y + Theme.S(6);
        Theme.Spaced(g, name.ToUpperInvariant(), Theme.Title, changed ? Theme.Hot : Theme.Acc2, x, y, 0.2);
        if (extra.Length > 0)
        {
            int ew = Math.Min(Theme.Measure(extra, Theme.UiTiny).Width, r.Width / 2);
            Theme.Text(g, extra, Theme.UiTiny, Theme.Mut, new Rectangle(r.Right - Theme.S(9) - ew, y - Theme.S(1), ew, Theme.S(14)));
        }
        int vy = y + Theme.Measure("A", Theme.Title).Height + Theme.S(4);
        // valor de 64 bits tem de caber inteiro: diminui a fonte quando a coluna e estreita
        string whole = string.Concat(value.Select(v => v.Text));
        int avail = r.Right - Theme.S(6) - x;
        Font vf = Theme.Value;
        foreach (var f in new[] { Theme.Value, Theme.Data, Theme.Cell, Theme.UiTiny })
        {
            vf = f;
            if (Theme.Measure(whole, f).Width <= avail) break;
        }
        foreach (var (text, color) in value)
        {
            if (text.Length == 0) continue;
            Color c = changed && color != Theme.Dim ? Theme.Hot : color;
            if (changed && color != Theme.Dim) Theme.Text(g, text, vf, Theme.Alpha(Theme.Hot, 0.35), x, vy + 1);
            Theme.Text(g, text, vf, c, x, vy);
            x += Theme.Measure(text, vf).Width;
        }
    }


    private void DrawAlign(Graphics g, Rectangle r, int mod)
    {
        bool good = mod is 0 or 8;
        float cx = r.X + Theme.S(30), cy = r.Y + Theme.S(30), rad = Theme.S(22);
        for (int i = 0; i < 16; i++)
        {
            double a0 = i / 16.0 * 360 - 90 + 2.3, sweep = 360 / 16.0 - 4.6;
            Color c = i <= mod ? (good ? Theme.Acc2 : Theme.Err) : Theme.Line;
            using var pen = new Pen(c, Theme.Sf(5));
            g.DrawArc(pen, cx - rad, cy - rad, rad * 2, rad * 2, (float)a0, (float)sweep);
        }
        {
            var big = Theme.Big;
            string m = mod.ToString(CultureInfo.InvariantCulture);
            var sz = Theme.Measure(m, big);
            Theme.Text(g, m, big, Theme.Ink, (int)(cx - sz.Width / 2f), (int)(cy - sz.Height / 2f));
            int tx = r.X + Theme.S(72);
            Theme.Text(g, $"RSP mod 16 = {mod}", big, Theme.Ink, tx, r.Y + Theme.S(6));
        }
        int ty = r.Y + Theme.S(28);
        string l1, l2;
        Color c2;
        if (_misaligned) { l1 = "acesso SSE desalinhado no crash"; l2 = "veja Explicação do crash"; c2 = Theme.Err; }
        else if (mod == 0) { l1 = "pronto para call externo"; l2 = "entrada de função espera 8"; c2 = Theme.Ok; }
        else if (mod == 8) { l1 = "como na entrada de função ✓"; l2 = "próximo call externo precisa de 0"; c2 = Theme.Ok; }
        else { l1 = "RSP fora do passo de 8 bytes"; l2 = "pilha corrompida ou dado empilhado"; c2 = Theme.Err; }
        Theme.Text(g, l1, Theme.UiTiny, c2, r.X + Theme.S(72), ty);
        Theme.Text(g, l2, Theme.UiTiny, Theme.Mut, r.X + Theme.S(72), ty + Theme.S(15));
    }
}

/// <summary>Torre da pilha por frame (coluna "Pilha · RSP").</summary>
public sealed class StackTower : ScrollPainted
{
    public sealed record Cell(long Offset, long Value, string Note, string Frame, bool Aligned16);
    private List<Cell> _cells = [];
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private readonly List<(Rectangle Bounds, string Note)> _noteRects = [];
    private string? _tipText;

    public void SetCells(List<Cell> cells) { _cells = cells; Invalidate(); }

    private static bool IsRet(Cell c) => c.Note.StartsWith("retorno", StringComparison.Ordinal);

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        _noteRects.Clear();
        int padX = Theme.S(10), y = Theme.S(8) - ScrollY, w = ContentWidth - 2 * padX;
        if (_cells.Count == 0)
        {
            Theme.Text(g, "sem processo", Theme.UiSmall, Theme.Dim, new Rectangle(0, Theme.S(8), ContentWidth, Theme.S(40)), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            SetContentHeight(0);
            return;
        }
        string? lastFrame = null;
        foreach (var c in _cells)
        {
            if (c.Frame != lastFrame)
            {
                y += Theme.S(6);
                string name = c.Frame;
                int sp = name.IndexOf(' ');
                if (name.StartsWith('#') && sp > 0) name = name[(sp + 1)..];
                Theme.Spaced(g, ("frame · " + name).ToUpperInvariant(), Theme.TitleSmall, Theme.Acc, padX, y, 0.18, padX + w);
                y += Theme.Measure("A", Theme.TitleSmall).Height + Theme.S(3);
                var lr = new Rectangle(padX, y, w, 1);
                using (var lg = new LinearGradientBrush(new Rectangle(padX, y, Math.Max(1, w), 1), Theme.Alpha(Theme.Acc, 0.5), Color.Transparent, 0f))
                    g.FillRectangle(lg, lr);
                y += Theme.S(4);
                lastFrame = c.Frame;
            }
            bool top = c.Offset == 0, ret = IsRet(c);
            int h = Theme.S(c.Note.Length > 0 ? 38 : 24);
            var r = new RectangleF(padX + 0.5f, y + 0.5f, w - 1, h - 1);
            if (top) Theme.Glow(g, Theme.Acc2, r, Theme.S(5), Theme.S(5), 0.25);
            Theme.FillRound(g, Color.FromArgb(4, 255, 255, 255), r, Theme.S(5));
            Theme.DrawRound(g, ret ? Theme.Alpha(Theme.Acc, 0.7) : Theme.Line, r, Theme.S(5));
            if (top)
            {
                using var b = new SolidBrush(Theme.Acc2);
                g.FillRectangle(b, padX + 1, y + Theme.S(2), Theme.S(3), h - Theme.S(4));
            }
            int tx = padX + Theme.S(8), ty = y + Theme.S(5);
            Theme.Text(g, "rsp+" + c.Offset.ToString(CultureInfo.InvariantCulture), Theme.Cell, Theme.Mut, tx, ty);
            string v = "0x" + c.Value.ToString("x", CultureInfo.InvariantCulture);
            Theme.Text(g, v, Theme.Cell, Theme.Ink, new Rectangle(tx + Theme.S(68), ty - Theme.S(1), w - Theme.S(68) - Theme.S(30), Theme.S(16)));
            if (c.Aligned16) Theme.Text(g, "16", Theme.Micro, Theme.Acc2, padX + w - Theme.S(16), y + Theme.S(5));
            if (c.Note.Length > 0)
            {
                var nr = new Rectangle(tx, ty + Theme.S(16), w - Theme.S(16), Theme.S(14));
                Theme.Text(g, c.Note, Theme.UiTiny, ret ? Theme.Acc : Theme.Mut, nr);
                _noteRects.Add((new Rectangle(padX, y, w, h), c.Note));
            }
            y += h + Theme.S(4);
        }
        SetContentHeight(y + ScrollY + Theme.S(8));
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        string? tip = _noteRects.FirstOrDefault(n => n.Bounds.Contains(e.Location)).Note;
        if (tip != _tipText) { _tipText = tip; _tip.SetToolTip(this, tip); }
    }
}

/// <summary>Bloco de texto do DocView.</summary>
public sealed record DocBlock(string Text, Font Font, Color Color, int Indent = 0, int SpaceBefore = 0, bool Boxed = false, string? BoxTitle = null);

/// <summary>Texto rico somente leitura (detalhe do achado, explicacao do crash) com quebra de linha e copia.</summary>
public sealed class DocView : ScrollPainted
{
    private List<DocBlock> _blocks = [];

    public DocView()
    {
        var menu = new ContextMenuStrip { Renderer = new ToolStripProfessionalRenderer(new DarkColors()), BackColor = Theme.Panel2, ForeColor = Theme.Ink };
        menu.Items.Add("Copiar texto", null, (_, _) => { string t = PlainText; if (t.Length > 0) Clipboard.SetText(t); });
        ContextMenuStrip = menu;
    }

    public string PlainText => string.Join(Environment.NewLine, _blocks.Select(b => (b.BoxTitle != null ? b.BoxTitle + ": " : "") + b.Text));

    public void SetBlocks(IEnumerable<DocBlock> blocks)
    {
        _blocks = blocks.ToList();
        VBar.Value = 0;
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        int padX = Theme.S(14), y = Theme.S(12) - ScrollY;
        int w = ContentWidth - 2 * padX;
        const TextFormatFlags wrap = TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding | TextFormatFlags.TextBoxControl;
        foreach (var b in _blocks)
        {
            y += Theme.S(b.SpaceBefore);
            int x = padX + Theme.S(b.Indent);
            int bw = Math.Max(Theme.S(40), w - Theme.S(b.Indent));
            if (b.Boxed)
            {
                int inner = bw - Theme.S(20);
                int th = b.BoxTitle != null ? Theme.Measure("A", Theme.TitleSmall).Height + Theme.S(4) : 0;
                var sz = TextRenderer.MeasureText(g, b.Text, b.Font, new Size(inner, int.MaxValue), wrap);
                var box = new RectangleF(x + 0.5f, y + 0.5f, bw - 1, sz.Height + th + Theme.S(16));
                Theme.Dashed(g, Theme.Line, box, Theme.S(4));
                if (b.BoxTitle != null) Theme.Spaced(g, b.BoxTitle.ToUpperInvariant(), Theme.TitleSmall, Theme.Acc2, x + Theme.S(10), y + Theme.S(8), 0.14);
                TextRenderer.DrawText(g, b.Text, b.Font, new Rectangle(x + Theme.S(10), y + Theme.S(8) + th, inner, sz.Height + 2), b.Color, wrap);
                y += (int)box.Height + Theme.S(4);
            }
            else
            {
                var sz = TextRenderer.MeasureText(g, b.Text.Length == 0 ? " " : b.Text, b.Font, new Size(bw, int.MaxValue), wrap);
                TextRenderer.DrawText(g, b.Text, b.Font, new Rectangle(x, y, bw, sz.Height + 2), b.Color, wrap);
                y += sz.Height + Theme.S(3);
            }
        }
        SetContentHeight(y + ScrollY + Theme.S(12));
    }

    private sealed class DarkColors : ProfessionalColorTable
    {
        public override Color MenuItemSelected => Theme.Mix(Theme.Panel2, Theme.Acc2, 0.18f);
        public override Color MenuItemBorder => Theme.Acc2;
        public override Color MenuBorder => Theme.Line;
        public override Color ToolStripDropDownBackground => Theme.Panel2;
        public override Color ImageMarginGradientBegin => Theme.Panel2;
        public override Color ImageMarginGradientMiddle => Theme.Panel2;
        public override Color ImageMarginGradientEnd => Theme.Panel2;
    }
}
