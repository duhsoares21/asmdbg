using System.Drawing.Drawing2D;
using System.Globalization;

namespace AsmdbgUI;

/// <summary>Mapa interativo dos registradores x86-64 (conteudo de docs/register-map.jpeg): cada nome e
/// clicavel; passar o mouse acende a familia inteira (RAX/EAX/AX/AH/AL) em todas as secoes.</summary>
public sealed class RegisterMapView : ScrollPainted
{
    public sealed record Spot(Rectangle Bounds, string Key);

    // itens que mudam com hover/selecao: a base e pintada sem estado; o estado e desenhado por cima
    private enum ItemKind { Pill, Link, Button }
    private sealed record Item(ItemKind Kind, Rectangle Bounds, string Key, string Label, Font Font, Color Color);

    private readonly List<Spot> _spots = [];
    private readonly List<Item> _items = [];
    private string? _hover, _selected;
    private int _vector;
    private int _vectorBits = 128;      // largura mostrada no bloco vetorial: a do nome escolhido
    private VectorRegisters? _vectorValues;
    private int _contentH;
    private Graphics? _g;

    private static Font? _fBig, _fHead, _fPill, _fPillSmall, _fText, _fTextBold, _fSmall, _fFoot;
    private static Font FBig => _fBig ??= Theme.Orb(28);
    private static Font FHead => _fHead ??= Theme.Orb(12);
    private static Font FPill => _fPill ??= Theme.Mono(12.5, FontStyle.Bold);
    private static Font FPillSmall => _fPillSmall ??= Theme.Mono(11, FontStyle.Bold);
    private static Font FText => _fText ??= Theme.Mono(12);
    private static Font FTextBold => _fTextBold ??= Theme.Mono(12, FontStyle.Bold);
    private static Font FSmall => _fSmall ??= Theme.Mono(10.5);
    private static Font FFoot => _fFoot ??= Theme.Mono(15, FontStyle.Italic);

    private static Color Gold => Theme.Num;

    public RegisterMapView()
    {
        SetStyle(ControlStyles.Selectable, true);
        Cursor = Cursors.Default;
    }

    /// <summary>Clique num nome (ou Selecionar): nome canonico do catalogo.</summary>
    public event Action<string>? SelectedChanged;
    public IReadOnlyList<Spot> Spots => _spots;
    public string? Selected => _selected;
    public int Vector => _vector;

    /// <summary>Registradores vetoriais do processo parado; null = sem processo.</summary>
    public void SetVectors(VectorRegisters? values)
    {
        if (values == null && _vectorValues == null) return;
        _vectorValues = values;
        Redraw();
    }

    public void Select(string name)
    {
        var r = RegisterCatalog.Find(name);
        if (r == null) return;
        var before = (_vector, _vectorBits);
        if (r.Kind == RegKind.Vector)
            (_vector, _vectorBits) = (int.Parse(r.Parent[3..], CultureInfo.InvariantCulture), r.Bits);
        _selected = r.Name;
        // a base so muda com o registrador vetorial (os nomes das barras e o valor mostrado)
        if ((_vector, _vectorBits) != before) { Render(null); Redraw(); } else Invalidate();
        SelectedChanged?.Invoke(r.Name);
    }

    /// <summary>Calcula as areas clicaveis sem pintar (testes e primeiro uso).</summary>
    public void LayoutNow() => Render(null);

    // O conteudo inteiro e pintado num buffer do tamanho do conteudo e so o trecho visivel e copiado
    // (o TextRenderer ignora TranslateTransform, entao nao da para pintar direto deslocado). O buffer e
    // um BufferedGraphics (DIB do GDI): num Bitmap cada chamada do TextRenderer converte a imagem
    // inteira para HDC (~1,3 ms por texto, ~450 ms por hover); no DIB sao ~0,03 ms.
    private readonly BufferedGraphicsContext _ctx = new();
    private BufferedGraphics? _buf;
    private Size _bufSize;
    private bool _dirty = true;

    private void Redraw() { _dirty = true; Invalidate(); }

    [System.Runtime.InteropServices.DllImport("gdi32.dll")]
    private static extern bool BitBlt(IntPtr dst, int x, int y, int w, int h, IntPtr src, int sx, int sy, int rop);

    protected override void OnPaint(PaintEventArgs e)
    {
        if (_contentH == 0) Render(null);
        var size = new Size(Math.Max(1, ContentWidth), Math.Max(1, _contentH));
        if (_buf == null || _bufSize != size)
        {
            _buf?.Dispose();
            _ctx.MaximumBuffer = new Size(size.Width + 1, size.Height + 1);
            _buf = _ctx.Allocate(e.Graphics, new Rectangle(Point.Empty, size));
            _bufSize = size;
            _dirty = true;
        }
        if (_dirty)
        {
            var bg = _buf.Graphics;
            bg.Clear(Theme.Bg);
            bg.SmoothingMode = SmoothingMode.AntiAlias;
            Render(bg);
            _dirty = false;
        }
        e.Graphics.Clear(Theme.Bg);
        int h = Math.Min(Height, size.Height - ScrollY);
        if (h <= 0) return;
        IntPtr dst = e.Graphics.GetHdc(), src = _buf.Graphics.GetHdc();
        try { BitBlt(dst, 0, 0, size.Width, h, src, 0, ScrollY, 0x00CC0020); }
        finally { _buf.Graphics.ReleaseHdc(src); e.Graphics.ReleaseHdc(dst); }
        // estado (familia, hover, selecao) por cima da base, so nos itens afetados e visiveis
        var g = e.Graphics;
        g.SmoothingMode = SmoothingMode.AntiAlias;
        foreach (var it in _items)
        {
            int state = StateOf(it);
            if (state == 0) continue;
            var r = new Rectangle(it.Bounds.X, it.Bounds.Y - ScrollY, it.Bounds.Width, it.Bounds.Height);
            if (r.Bottom < 0 || r.Y > Height) continue;
            DrawItem(g, it, r, state);
        }
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) { _buf?.Dispose(); _ctx.Dispose(); }
        base.Dispose(disposing);
    }

    protected override void OnResize(EventArgs e) { base.OnResize(e); Render(null); Redraw(); }

    // ───────────────────────── layout + pintura (g == null: so mede) ─────────────────────────
    private void Render(Graphics? g)
    {
        _g = g;
        _spots.Clear();
        _items.Clear();
        int m = Theme.S(16), gap = Theme.S(12);
        int w = Math.Max(Theme.S(640), ContentWidth) - 2 * m;
        int y = Theme.S(12);
        y = Header(m, y, w) + gap;

        Title(m, y, "REGISTRADORES DE USO GERAL", Theme.Acc2);
        y += Theme.S(26);
        bool wide = w >= Theme.S(1150);
        int rowH = Theme.S(30), panelH = Theme.S(40) + 8 * rowH + Theme.S(8);
        if (wide)
        {
            int[] ws = Split(w, gap, 445, 347, 409, 244);
            int x = m;
            LegacyPanel(new Rectangle(x, y, ws[0], panelH)); x += ws[0] + gap;
            LowBytePanel(new Rectangle(x, y, ws[1], panelH)); x += ws[1] + gap;
            ExtendedPanel(new Rectangle(x, y, ws[2], panelH)); x += ws[2] + gap;
            NotesPanel(new Rectangle(x, y, ws[3], panelH));
            y += panelH + gap;
        }
        else
        {
            int[] ws = Split(w, gap, 1, 1);
            LegacyPanel(new Rectangle(m, y, ws[0], panelH));
            LowBytePanel(new Rectangle(m + ws[0] + gap, y, ws[1], panelH));
            y += panelH + gap;
            ExtendedPanel(new Rectangle(m, y, ws[0], panelH));
            NotesPanel(new Rectangle(m + ws[0] + gap, y, ws[1], panelH));
            y += panelH + gap;
        }

        int simdH = Theme.S(350);
        if (wide)
        {
            int[] ws = Split(w, gap, 1150, 340);
            simdH = Math.Max(simdH, OthersPanel(new Rectangle(m + ws[0] + gap, y, ws[1], 0), measure: true));
            SimdPanel(new Rectangle(m, y, ws[0], simdH));
            OthersPanel(new Rectangle(m + ws[0] + gap, y, ws[1], simdH));
            y += simdH + gap;
        }
        else
        {
            simdH += Theme.S(210);      // o bloco vetorial ocupa a largura toda; o resto vai embaixo dele
            SimdPanel(new Rectangle(m, y, w, simdH), stacked: true); y += simdH + gap;
            int oh = OthersPanel(new Rectangle(m, y, w, 0), measure: true);
            OthersPanel(new Rectangle(m, y, w, oh)); y += oh + gap;
        }

        int bottomH = Theme.S(190);
        if (wide)
        {
            int[] ws = Split(w, gap, 760, 375, 340);
            QuickRefPanel(new Rectangle(m, y, ws[0], bottomH));
            BehaviorPanel(new Rectangle(m + ws[0] + gap, y, ws[1], bottomH));
            AvailabilityPanel(new Rectangle(m + ws[0] + ws[1] + 2 * gap, y, ws[2], bottomH));
            y += bottomH + gap;
        }
        else
        {
            QuickRefPanel(new Rectangle(m, y, w, bottomH)); y += bottomH + gap;
            int[] ws = Split(w, gap, 1, 1);
            BehaviorPanel(new Rectangle(m, y, ws[0], bottomH));
            AvailabilityPanel(new Rectangle(m + ws[0] + gap, y, ws[1], bottomH));
            y += bottomH + gap;
        }
        y = Footer(m, y, w);
        _contentH = y + Theme.S(12);
        if (g == null) SetContentHeight(_contentH);
        _g = null;
    }

    private static int[] Split(int total, int gap, params int[] weights)
    {
        int avail = total - gap * (weights.Length - 1);
        int sum = weights.Sum();
        var ws = weights.Select(x => avail * x / sum).ToArray();
        ws[^1] = avail - ws[..^1].Sum();
        return ws;
    }

    private int Header(int x, int y, int w)
    {
        int h = Theme.S(96);
        var g = _g;
        if (g != null)
        {
            if (Theme.Decoration) Sun(g, new Rectangle(x + w - Theme.S(170), y + Theme.S(4), Theme.S(150), Theme.S(150)), y + h);
            var s1 = Theme.Measure("x86-64", FBig);
            Theme.Text(g, "x86-64", FBig, Theme.Acc2, x, y + Theme.S(6));
            Theme.Text(g, "REGISTRADORES", FBig, Theme.Acc, x + s1.Width + Theme.S(14), y + Theme.S(6));
            Theme.Spaced(g, "MAPA DE REGISTRADORES DA ARQUITETURA", Theme.TitleSmall, Theme.Ink, x + Theme.S(2), y + Theme.S(58), 0.32, x + w);
            using var pen = new Pen(Theme.Alpha(Theme.Acc2, 0.5));
            g.DrawLine(pen, x, y + h, x + w, y + h);
        }
        return y + h;
    }

    private static void Sun(Graphics g, Rectangle r, int horizon)
    {
        var state = g.Save();
        g.SetClip(new Rectangle(r.X, r.Y, r.Width, horizon - r.Y));
        using (var lg = new LinearGradientBrush(r, Gold, Theme.Acc, 90f)) g.FillEllipse(lg, r);
        using (var band = new SolidBrush(Theme.Bg))
            for (int i = 0; i < 5; i++)
            {
                int by = r.Y + r.Height / 2 + i * Theme.S(12);
                g.FillRectangle(band, r.X, by, r.Width, Theme.S(2 + i));
            }
        g.Restore(state);
    }

    private void Title(int x, int y, string text, Color c)
    {
        if (_g != null) Theme.Spaced(_g, text, FHead, c, x, y, 0.12);
    }

    private Rectangle Panel(Rectangle r, string title, Color border, string? icon = null)
    {
        var g = _g;
        if (g != null && r.Height > 0)
        {
            Theme.FillRound(g, Theme.Panel, r, Theme.S(8));
            Theme.DrawRound(g, Theme.Alpha(border, 0.9), r, Theme.S(8), 1.4f);
            if (Theme.Decoration) Theme.InnerGlow(g, border, r, Theme.S(8), Theme.S(6), 0.12);
            int tx = r.X + Theme.S(12);
            if (icon != null)
            {
                Theme.Text(g, icon, Theme.Icon, Theme.Acc2, new Rectangle(tx, r.Y + Theme.S(8), Theme.S(20), Theme.S(22)), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                tx += Theme.S(24);
            }
            Theme.Text(g, title, FTextBold, border, new Rectangle(tx, r.Y + Theme.S(8), r.Right - tx - Theme.S(8), Theme.S(22)));
        }
        return new Rectangle(r.X + Theme.S(12), r.Y + Theme.S(38), r.Width - Theme.S(24), r.Height - Theme.S(46));
    }

    // ───────────── pills ─────────────
    private string? FamilyOf(string? key) => key == null ? null : RegisterCatalog.Find(key)?.Parent;

    private void Pill(Rectangle r, string name, string? label = null, Font? font = null)
    {
        var info = RegisterCatalog.Find(name);
        string key = info?.Name ?? name;
        var c = info == null ? Theme.Acc2 : RegisterCatalog.ColorOf(info.Bits);
        _spots.Add(new Spot(r, key));
        _items.Add(new Item(ItemKind.Pill, r, key, label ?? name, font ?? FPill, c));
        if (_g != null) DrawPill(_g, r, label ?? name, font ?? FPill, c, 0);
    }

    /// <summary>0 = normal, 1 = familia, 2 = sob o mouse, 3 = selecionado.</summary>
    private int StateOf(Item it)
    {
        if (it.Kind == ItemKind.Button) return it.Key == _hover ? 2 : 0;
        var info = RegisterCatalog.Find(it.Key);
        if (info == null) return 0;
        if (info.Name == _selected) return 3;
        if (info.Name == _hover) return 2;
        if (it.Kind == ItemKind.Pill && (info.Parent == FamilyOf(_hover) || info.Parent == FamilyOf(_selected))) return 1;
        return 0;
    }

    private static void DrawPill(Graphics g, Rectangle r, string label, Font font, Color c, int state)
    {
        float rad = r.Height / 2f;
        if (state > 0) Theme.FillRound(g, Theme.Panel, RectangleF.Inflate(r, 1, 1), rad + 1); // cobre a pilula da base
        if (state == 3 && Theme.Decoration) Theme.Glow(g, c, r, rad, Theme.S(6), 0.5);
        Theme.FillRound(g, Theme.Alpha(c, state switch { 3 => 0.5, 2 => 0.38, 1 => 0.24, _ => 0.1 }), r, rad);
        Theme.DrawRound(g, state >= 2 ? Theme.Strong : c, r, rad, state == 3 ? 2f : 1.4f);
        Theme.Text(g, label, font, Theme.Ink, r, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
    }

    private void DrawItem(Graphics g, Item it, Rectangle r, int state)
    {
        switch (it.Kind)
        {
            case ItemKind.Pill: DrawPill(g, r, it.Label, it.Font, it.Color, state); break;
            case ItemKind.Link:
                if (state == 0) return;
                Theme.FillRound(g, Theme.Alpha(it.Color, 0.2), r, Theme.S(4));
                break;
            case ItemKind.Button:
                if (state == 0) return;
                Theme.FillRound(g, Theme.Panel, r, Theme.S(4));
                Theme.FillRound(g, Theme.Alpha(Theme.Acc2, 0.35), r, Theme.S(4));
                Theme.DrawRound(g, Theme.Acc2, r, Theme.S(4));
                Theme.Text(g, it.Label, Theme.Icon, Theme.Ink, r, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                break;
        }
    }

    private void Arrow(int x1, int x2, int y)
    {
        var g = _g;
        if (g == null || x2 - x1 < Theme.S(6)) return;
        using var pen = new Pen(Theme.Alpha(Theme.Acc2, 0.8), 1.4f);
        g.DrawLine(pen, x1 + Theme.S(3), y, x2 - Theme.S(3), y);
        g.DrawLine(pen, x2 - Theme.S(8), y - Theme.S(4), x2 - Theme.S(3), y);
        g.DrawLine(pen, x2 - Theme.S(8), y + Theme.S(4), x2 - Theme.S(3), y);
    }

    /// <summary>Cadeia 64 → 32 → 16 → 8 (ou 8 alto/baixo empilhados).</summary>
    private void Chain(Rectangle row, string q, string d, string w, string b, string? h)
    {
        int arrow = Theme.S(20);
        int pw = Math.Min(Theme.S(86), (row.Width - 3 * arrow) / 4);
        int ph = Math.Min(Theme.S(24), row.Height - Theme.S(4));
        int cy = row.Y + row.Height / 2;
        int x = row.X;
        Pill(new Rectangle(x, cy - ph / 2, pw, ph), q); Arrow(x + pw, x + pw + arrow, cy); x += pw + arrow;
        Pill(new Rectangle(x, cy - ph / 2, pw, ph), d); Arrow(x + pw, x + pw + arrow, cy); x += pw + arrow;
        Pill(new Rectangle(x, cy - ph / 2, pw, ph), w);
        if (h == null)
        {
            Arrow(x + pw, x + pw + arrow, cy); x += pw + arrow;
            Pill(new Rectangle(x, cy - ph / 2, pw, ph), b);
            return;
        }
        // garfo: AX -> AH (bits 15-8) em cima e AL (7-0) embaixo
        int fx = x + pw, nx = x + pw + arrow;
        int sh = Math.Max(Theme.S(14), row.Height / 2 - Theme.S(2));
        int yh = cy - sh - Theme.S(1), yl = cy + Theme.S(1);
        if (_g != null)
        {
            using var pen = new Pen(Theme.Alpha(Theme.Acc2, 0.8), 1.4f);
            int mx = fx + arrow / 2;
            _g.DrawLine(pen, fx + Theme.S(3), cy, mx, cy);
            _g.DrawLine(pen, mx, yh + sh / 2, mx, yl + sh / 2);
            _g.DrawLine(pen, mx, yh + sh / 2, nx - Theme.S(3), yh + sh / 2);
            _g.DrawLine(pen, mx, yl + sh / 2, nx - Theme.S(3), yl + sh / 2);
        }
        Pill(new Rectangle(nx, yh, pw, sh), h, font: FPillSmall);
        Pill(new Rectangle(nx, yl, pw, sh), b, font: FPillSmall);
    }

    private void Rows(Rectangle inner, int count, Action<int, Rectangle> each)
    {
        int rh = inner.Height / count;
        for (int i = 0; i < count; i++) each(i, new Rectangle(inner.X, inner.Y + i * rh, inner.Width, rh));
    }

    private void LegacyPanel(Rectangle r)
    {
        var inner = Panel(r, "Aliases de byte legados (AX, BX, CX, DX)", Gold);
        Rows(inner, 4, (i, row) => { var t = RegisterCatalog.Gprs[i]; Chain(row, t.Q, t.D, t.W, t.B, t.H); });
    }

    private void LowBytePanel(Rectangle r)
    {
        var inner = Panel(r, "Aliases de byte baixo", Theme.Current.Width16);
        Rows(inner, 4, (i, row) => { var t = RegisterCatalog.Gprs[4 + i]; Chain(row, t.Q, t.D, t.W, t.B, null); });
    }

    private void ExtendedPanel(Rectangle r)
    {
        var inner = Panel(r, "Registradores estendidos (R8–R15)", Theme.Current.Width64);
        Rows(inner, 8, (i, row) => { var t = RegisterCatalog.Gprs[8 + i]; Chain(row, t.Q, t.D, t.W, t.B, null); });
    }

    private void NotesPanel(Rectangle r)
    {
        var inner = Panel(r, "NOTAS DOS GPR", Gold);
        int y = inner.Y;
        y = Bullet(inner.X, y, inner.Width, "•", Theme.Ink, [("Escrita de 32 bits (estilo EAX) ", Theme.Ink), ("zera", Gold), (" os bits 63–32.", Theme.Ink)]) + Theme.S(12);
        y = Bullet(inner.X, y, inner.Width, "•", Theme.Ink, [("Escrita de 8 e 16 bits ", Theme.Ink), ("preserva", Gold), (" os outros bits.", Theme.Ink)]) + Theme.S(12);
        Bullet(inner.X, y, inner.Width, "•", Theme.Ink, [("AH/BH/CH/DH são os bits 15–8; indisponíveis com ", Theme.Ink), ("prefixo REX", Theme.Warn), (".", Theme.Ink)]);
    }

    /// <summary>Texto com trechos coloridos e quebra por palavra; devolve o y final.</summary>
    private int Bullet(int x, int y, int w, string mark, Color markColor, (string Text, Color Color)[] runs, Font? font = null)
    {
        font ??= FText;
        int lh = Theme.Measure("Ag", font).Height + Theme.S(2);
        int mw = mark.Length > 0 ? Theme.Measure(mark + " ", font).Width : 0;
        if (_g != null && mark.Length > 0) Theme.Text(_g, mark, font, markColor, x, y);
        int cx = x + mw, right = x + w;
        foreach (var (text, color) in runs)
            foreach (var word in System.Text.RegularExpressions.Regex.Split(text, @"(?<= )"))
            {
                if (word.Length == 0) continue;
                int ww = TextRenderer.MeasureText(word, font, Size.Empty, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix).Width;
                if (cx + ww > right && cx > x + mw) { cx = x + mw; y += lh; }
                if (_g != null) TextRenderer.DrawText(_g, word, font, new Point(cx, y), color, TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
                cx += ww;
            }
        return y + lh;
    }

    // ───────────── SIMD ─────────────
    private void SimdPanel(Rectangle r, bool stacked = false)
    {
        var inner = Panel(r, "SIMD / VETORIAIS — VISÕES SOBREPOSTAS", Theme.Acc2);
        int gap = Theme.S(18), x = inner.X, top = inner.Y;
        int[] cols;                     // nomes, mascaras, MXCSR (os dois ultimos um sobre o outro na janela larga)
        if (stacked)
        {
            cols = Split(inner.Width, gap, 300, 270, 270);
            int blockH = inner.Height - Theme.S(210);
            VectorBlock(new Rectangle(x, top, inner.Width, blockH));
            top += blockH + Theme.S(12);
        }
        else
        {
            int[] all = Split(inner.Width, gap, 520, 300, 270);
            VectorBlock(new Rectangle(x, top, all[0], inner.Height));
            x += all[0] + gap;
            cols = [all[1], all[2], all[2]];
        }
        int y = top;
        if (_g != null) Theme.Text(_g, "Mesmo padrão de nomes:", FTextBold, Theme.Ink, x, y);
        y += Theme.S(26);
        foreach (var (label, key, size) in new[] { ("XMM0–XMM15", "XMM0", "128 bits"), ("YMM0–YMM15", "YMM0", "256 bits"), ("ZMM0–ZMM31", "ZMM0", "512 bits") })
        {
            var lr = new Rectangle(x, y, Theme.Measure(label, FTextBold).Width + Theme.S(4), Theme.S(22));
            LinkText(lr, label, key, Gold);
            if (_g != null) Theme.Text(_g, "· " + size, FText, Theme.Ink, lr.Right + Theme.S(4), y + Theme.S(2));
            y += Theme.S(26);
        }
        if (_g != null) Theme.Text(_g, "(AVX-512)", FText, Theme.Ink, x, y);
        y += Theme.S(30);
        Bullet(x, y, cols[0], "", Theme.Mut, [("XMM16–31 e YMM16–31 também existem com AVX-512 (EVEX). Clique num nome para ver o registrador.", Theme.Mut)], FSmall);
        x += cols[0] + gap;
        int ch = stacked ? Theme.S(146) : (inner.Height - Theme.S(12)) / 2;
        MaskCard(new Rectangle(x, top, cols[1], ch));
        MxcsrCard(stacked ? new Rectangle(x + cols[1] + gap, top, cols[2], ch) : new Rectangle(x, top + ch + Theme.S(12), cols[2], ch));
    }

    private void LinkText(Rectangle r, string text, string key, Color c)
    {
        _spots.Add(new Spot(r, key));
        _items.Add(new Item(ItemKind.Link, r, RegisterCatalog.Find(key)?.Name ?? key, text, FTextBold, c));
        if (_g != null) Theme.Text(_g, text, FTextBold, c, new Rectangle(r.X + Theme.S(2), r.Y, r.Width, r.Height));
    }

    /// <summary>Um registrador vetorial por vez (◀ ▶): as barras ZMM/YMM/XMM e o valor do nome escolhido.</summary>
    private void VectorBlock(Rectangle r)
    {
        int n = _vector;
        string title = $"Registrador vetorial {n}";
        var g = _g;
        if (g != null) Theme.Text(g, title, FTextBold, Theme.Ink, r.X, r.Y);
        int tw = Theme.Measure(title, FTextBold).Width;
        var minus = new Rectangle(r.X + tw + Theme.S(12), r.Y - Theme.S(1), Theme.S(22), Theme.S(20));
        var plus = new Rectangle(minus.Right + Theme.S(4), minus.Y, Theme.S(22), Theme.S(20));
        foreach (var (rect, glyph, key) in new[] { (minus, "◀", "@V-"), (plus, "▶", "@V+") })
        {
            _spots.Add(new Spot(rect, key));
            _items.Add(new Item(ItemKind.Button, rect, key, glyph, Theme.Icon, Theme.Acc2));
            if (g == null) continue;
            Theme.FillRound(g, Theme.Alpha(Theme.Acc2, 0.12), rect, Theme.S(4));
            Theme.DrawRound(g, Theme.Acc2, rect, Theme.S(4));
            Theme.Text(g, glyph, Theme.Icon, Theme.Ink, rect, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        }
        int y = r.Y + Theme.S(28);
        int bw = r.Width, bh = Theme.S(26);
        // bit 511 a esquerda, 0 a direita: XMM e YMM sao a parte baixa do mesmo ZMM
        foreach (var (prefix, bits) in new[] { ("ZMM", 512), ("YMM", 256), ("XMM", 128) })
        {
            int w = bw * bits / 512;
            var br = new Rectangle(r.X + bw - w, y, w, bh);
            string name = $"{prefix}{n}";
            Pill(br, name, $"{name} · {bits - 1}–0");
            y += bh + Theme.S(5);
        }
        if (g != null)
            foreach (var (bit, frac) in new[] { (511, 0.0), (255, 0.5), (127, 0.75), (0, 1.0) })
            {
                string t = bit.ToString(CultureInfo.InvariantCulture);
                int tx = r.X + (int)(bw * frac) - (frac >= 1 ? Theme.Measure(t, FSmall).Width : frac > 0 ? Theme.Measure(t, FSmall).Width / 2 : 0);
                Theme.Text(g, t, FSmall, Theme.Mut, tx, y);
            }
        if (g != null) VectorValues(g, new Rectangle(r.X, y + Theme.S(20), r.Width, r.Bottom - y - Theme.S(20)), n);
    }

    /// <summary>Hex e as leituras do valor em colunas alinhadas pelos bits (bit alto a esquerda), 128 bits por
    /// linha. O bloco tem altura para 7 linhas: o int8 so cabe no XMM, e o ZMM mostra so o hex.</summary>
    private void VectorValues(Graphics g, Rectangle r, int n)
    {
        string name = $"{VectorPrefix(_vectorBits)}{n}";
        var value = _vectorValues?.Widest(n, _vectorBits);
        if (value == null)
        {
            Bullet(r.X, r.Y, r.Width, "", Theme.Mut, [(VectorRegisters.Missing(_vectorValues, name, n, _vectorBits), Theme.Mut)], FSmall);
            return;
        }
        int rowH = Theme.S(20), label = Theme.S(52), y = r.Y;
        void Row(string type, string[] cells, Color color)
        {
            if (type.Length > 0) Theme.Text(g, type, FSmall, Theme.Mut, new Rectangle(r.X, y, label, rowH));
            int w = r.Width - label;
            for (int i = 0; i < cells.Length; i++)
            {
                int left = r.X + label + w * i / cells.Length, right = r.X + label + w * (i + 1) / cells.Length;
                var cell = new Rectangle(left, y + 1, right - left - Theme.S(2), rowH - Theme.S(2));
                Theme.FillRound(g, Theme.Panel2, cell, Theme.S(3));
                Theme.Text(g, cells[i], FSmall, color, cell, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis);
            }
            y += rowH;
        }
        string note = value.Bits == _vectorBits ? "elemento 0 à direita"
            : _vectorValues!.IsAvailable(n, _vectorBits) ? $"{name} não informado" : $"{name} não disponível nesta CPU";
        if (value.Bits > 128) note += value.Bits > 256 ? "; leituras ao lado" : "; int8 ao lado";
        Theme.Text(g, $"Valor de {VectorPrefix(value.Bits)}{n} ({note})", FSmall, Theme.Mut, new Rectangle(r.X, y, r.Width, Theme.S(18)));
        y += Theme.S(18);
        string digits = value.Hex[2..];
        for (int i = 0; i < digits.Length; i += 32)
            Row(i == 0 ? "hex" : "", [(value.Bits == 128 ? "0x" : "") + digits.Substring(i, 32)], Theme.Ok);
        if (value.Bits > 256) return;
        foreach (var (type, elements) in value.Readings(digits: 5))
        {
            if (type == "int8" && value.Bits > 128) continue;
            var high = elements.Reverse().ToArray();
            int perRow = type == "int8" ? 8 : 4;
            for (int i = 0; i < high.Length; i += perRow) Row(i == 0 ? type : "", high[i..Math.Min(high.Length, i + perRow)], Theme.Ink);
        }
    }

    private static string VectorPrefix(int bits) => bits switch { 512 => "ZMM", 256 => "YMM", _ => "XMM" };

    private void MaskCard(Rectangle r)
    {
        var inner = Panel(r, "K0–K7 · 63–0", Theme.Current.Width16);
        int y = Bullet(inner.X, inner.Y - Theme.S(8), inner.Width, "", Theme.Mut, [("(registradores de máscara do AVX-512)", Theme.Mut)], FSmall) + Theme.S(2);
        int pw = (inner.Width - 3 * Theme.S(6)) / 4, ph = Theme.S(22);
        for (int k = 0; k < 8; k++)
        {
            int col = k % 4, row = k / 4;
            Pill(new Rectangle(inner.X + col * (pw + Theme.S(6)), y + row * (ph + Theme.S(6)), pw, ph), $"K{k}", font: FPillSmall);
        }
    }

    private void MxcsrCard(Rectangle r)
    {
        var inner = Panel(r, "MXCSR · 31–0", Theme.Current.Width16);
        int y = Bullet(inner.X, inner.Y - Theme.S(8), inner.Width, "", Theme.Mut, [("(controle / estado do SSE)", Theme.Mut)], FSmall) + Theme.S(2);
        Pill(new Rectangle(inner.X, y, Math.Min(inner.Width, Theme.S(140)), Theme.S(24)), "MXCSR");
        Bullet(inner.X, y + Theme.S(32), inner.Width, "", Theme.Mut, [("arredondamento · FZ · DAZ · exceções", Theme.Mut)], FSmall);
    }

    // ───────────── outros ─────────────
    private int OthersPanel(Rectangle r, bool measure = false)
    {
        var saved = _g;
        if (measure) _g = null;
        int spotsBefore = _spots.Count;
        var inner = Panel(r.Height > 0 ? r : new Rectangle(r.X, r.Y, r.Width, Theme.S(400)), "OUTROS REGISTRADORES DA ARQUITETURA", Theme.Acc2);
        int y = inner.Y;
        var rows = new (string Icon, string[] Names, string Caption)[]
        {
            ("➜", ["RIP"], "63–0 · ponteiro de instrução"),
            ("⚑", ["RFLAGS"], "63–0 · flags"),
            ("◈", RegisterCatalog.Segments, "(seletores de 16 bits)"),
            ("⚙", RegisterCatalog.Controls, "(CR1 reservado)"),
            ("✱", RegisterCatalog.Debugs, "(registradores de depuração)"),
            ("▣", [.. Enumerable.Range(0, 8).Select(i => $"ST({i})")], "(x87 de 80 bits)"),
        };
        foreach (var (icon, names, caption) in rows)
        {
            if (_g != null) Theme.Text(_g, icon, Theme.Icon, Theme.Acc2, new Rectangle(inner.X, y, Theme.S(22), Theme.S(22)), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            int x = inner.X + Theme.S(28), right = inner.Right;
            foreach (var n in names)
            {
                int pw = Theme.Measure(n, FPillSmall).Width + Theme.S(16);
                if (x + pw > right) { x = inner.X + Theme.S(28); y += Theme.S(26); }
                Pill(new Rectangle(x, y, pw, Theme.S(22)), n, font: FPillSmall);
                x += pw + Theme.S(5);
            }
            y += Theme.S(24);
            if (_g != null) Theme.Text(_g, caption, FSmall, Theme.Mut, inner.X + Theme.S(28), y);
            y += Theme.S(22);
        }
        int needed = y - r.Y + Theme.S(4);
        if (measure)
        {
            _spots.RemoveRange(spotsBefore, _spots.Count - spotsBefore);
            _g = saved;
        }
        return needed;
    }

    // ───────────── fileira de baixo ─────────────
    private void QuickRefPanel(Rectangle r)
    {
        var inner = Panel(r, "REFERÊNCIA RÁPIDA", Theme.Acc2);
        int[] cols = Split(inner.Width, Theme.S(10), 1, 1, 1, 1);
        var cards = new (string Title, int Bits, string[][] Lines)[]
        {
            ("64 bits (QWORD)", 64, [["RAX", "RBX", "RCX", "RDX"], ["RSI", "RDI", "RBP", "RSP"], ["R8–R15"]]),
            ("32 bits (DWORD)", 32, [["EAX", "EBX", "ECX", "EDX"], ["ESI", "EDI", "EBP", "ESP"], ["R8D–R15D"]]),
            ("16 bits (WORD)", 16, [["AX", "BX", "CX", "DX"], ["SI", "DI", "BP", "SP"], ["R8W–R15W"]]),
            ("8 bits (BYTE)", 8, [["AL", "BL", "CL", "DL"], ["SIL", "DIL", "BPL", "SPL"], ["R8B–R15B"]]),
        };
        int x = inner.X;
        for (int i = 0; i < 4; i++)
        {
            var (title, bits, lines) = cards[i];
            var c = RegisterCatalog.ColorOf(bits);
            var cr = new Rectangle(x, inner.Y - Theme.S(4), cols[i], inner.Height + Theme.S(4));
            if (_g != null)
            {
                Theme.FillRound(_g, Theme.Alpha(c, 0.07), cr, Theme.S(6));
                Theme.DrawRound(_g, Theme.Alpha(c, 0.8), cr, Theme.S(6));
                Theme.Text(_g, title, FTextBold, c, new Rectangle(cr.X + Theme.S(8), cr.Y + Theme.S(6), cr.Width - Theme.S(12), Theme.S(20)));
            }
            int y = cr.Y + Theme.S(32);
            foreach (var line in lines)
            {
                int cx = cr.X + Theme.S(8);
                foreach (var name in line)
                {
                    string key = name.Contains('–') ? name[..name.IndexOf('–')] : name;
                    var lr = new Rectangle(cx, y, Theme.Measure(name, FTextBold).Width + Theme.S(4), Theme.S(20));
                    LinkText(lr, name, key, Theme.Ink);
                    cx = lr.Right + Theme.S(2);
                }
                y += Theme.S(24);
            }
            x += cols[i] + Theme.S(10);
        }
    }

    private void BehaviorPanel(Rectangle r)
    {
        var inner = Panel(r, "COMPORTAMENTO DA ARQUITETURA", Gold);
        int y = inner.Y;
        foreach (var runs in new (string, Color)[][]
        {
            [("Escrita de 32 bits: ", Theme.Ink), ("zera os 32 bits altos", Gold)],
            [("Escrita de 8/16 bits: ", Theme.Ink), ("preserva os bits altos", Gold)],
            [("AH/BH/CH/DH: ", Theme.Ink), ("só os bits 15–8", Theme.Ink)],
            [("Prefixo REX: ", Gold), ("sem AH/BH/CH/DH", Theme.Ink)],
        })
            y = Bullet(inner.X, y, inner.Width, "✓", Theme.Ok, runs) + Theme.S(8);
    }

    private void AvailabilityPanel(Rectangle r)
    {
        var inner = Panel(r, "DISPONIBILIDADE", Gold, icon: "ⓘ");
        Bullet(inner.X, inner.Y, inner.Width, "", Theme.Ink,
            [("A quantidade de registradores SIMD depende dos recursos da CPU e do que o sistema operacional habilitou. ", Theme.Ink),
             ("Registradores de controle e de depuração são privilegiados. ", Theme.Ink),
             ("MSRs dependem do modelo e ficam de fora.", Theme.Ink)]);
    }

    private int Footer(int x, int y, int w)
    {
        int h = Theme.S(44);
        if (_g != null)
        {
            if (Theme.Decoration)
            {
                using var pen = new Pen(Theme.Alpha(Theme.Acc, 0.35));
                for (int i = 0; i < 6; i++) _g.DrawLine(pen, x, y + h - Theme.S(4) - i * Theme.S(6), x + w, y + h - Theme.S(4) - i * Theme.S(6));
            }
            string t = "Conheça seus registradores. Domine a arquitetura.";
            var sz = Theme.Measure(t, FFoot);
            Theme.Text(_g, t, FFoot, Theme.Acc, x + (w - sz.Width) / 2, y + Theme.S(6));
        }
        return y + h;
    }

    // ───────────── mouse/teclado ─────────────
    private Spot? Hit(Point p)
    {
        var c = new Point(p.X, p.Y + ScrollY);
        for (int i = _spots.Count - 1; i >= 0; i--) if (_spots[i].Bounds.Contains(c)) return _spots[i];
        return null;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        var s = Hit(e.Location);
        string? key = s?.Key;
        Cursor = s != null ? Cursors.Hand : Cursors.Default;
        if (key == _hover) return;
        _hover = key;
        Invalidate();
    }

    protected override void OnMouseLeave(EventArgs e) { _hover = null; Invalidate(); base.OnMouseLeave(e); }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus();
        if (e.Button != MouseButtons.Left || Hit(e.Location) is not Spot s) return;
        if (s.Key.StartsWith('@'))
        {
            int n = (_vector + (s.Key == "@V+" ? 1 : -1) + 32) % 32;
            var cur = _selected == null ? null : RegisterCatalog.Find(_selected);
            Select(cur is { Kind: RegKind.Vector } ? cur.Name[..3] + n.ToString(CultureInfo.InvariantCulture) : $"XMM{n}");
            return;
        }
        Select(s.Key);
    }
}

/// <summary>Faixa de bits do registrador escolhido: a familia inteira alinhada pelos bits (bit alto a
/// esquerda), o nome escolhido em destaque e, com processo parado, os bytes atuais.</summary>
public sealed class RegisterBits : NeonControl
{
    private RegInfo? _reg;
    private ulong? _value;
    private static Font? _f, _fb;
    private static Font F => _f ??= Theme.Mono(10.5);
    private static Font FB => _fb ??= Theme.Mono(11, FontStyle.Bold);

    public void Set(RegInfo? reg, ulong? parentValue)
    {
        _reg = reg;
        _value = parentValue;
        Height = PreferredHeight(reg, parentValue != null);
        Invalidate();
    }

    /// <summary>Altura para a familia (uma faixa por nome) mais a linha de bytes; flags/MXCSR fixas.</summary>
    public static int PreferredHeight(RegInfo? reg, bool hasValue) => reg?.Kind switch
    {
        null => Theme.S(44),
        RegKind.Flags => Theme.S(84),
        RegKind.Mxcsr => Theme.S(146),
        _ => Theme.S(20) + (hasValue && reg.Bits <= 64 ? Theme.S(26) : 0) + RegisterCatalog.Family(reg.Name).Count * Theme.S(22) + Theme.S(24),
    };

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        if (_reg == null) { Theme.Text(g, "Clique num registrador do mapa.", Theme.UiSmall, Theme.Mut, new Rectangle(Theme.S(12), Theme.S(10), Width - Theme.S(20), Theme.S(20))); return; }
        int x0 = Theme.S(12), w = Width - Theme.S(24), y = Theme.S(10);
        if (_reg.Kind == RegKind.Flags) { Flags(g, x0, y, w); return; }
        if (_reg.Kind == RegKind.Mxcsr) { Mxcsr(g, x0, y, w); return; }
        var fam = RegisterCatalog.Family(_reg.Name);
        int top = fam.Max(f => f.Hi) + 1;
        int rowH = Theme.S(22);
        // bytes do valor atual (GPR/RIP)
        if (_value is ulong v && top <= 64)
        {
            int nb = top / 8, cw = w / Math.Max(1, nb);
            for (int i = 0; i < nb; i++)
            {
                int bitLo = (nb - 1 - i) * 8;
                byte b = (byte)(v >> bitLo);
                bool inSel = bitLo >= _reg.Lo && bitLo + 7 <= _reg.Hi;
                var cr = new Rectangle(x0 + i * cw, y, cw - Theme.S(2), Theme.S(20));
                Theme.FillRound(g, inSel ? Theme.Alpha(RegisterCatalog.ColorOf(_reg.Bits), 0.4) : Theme.Panel2, cr, Theme.S(3));
                Theme.Text(g, b.ToString("X2", CultureInfo.InvariantCulture), FB, inSel ? Theme.Strong : Theme.Mut, cr, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            }
            y += Theme.S(26);
        }
        foreach (var f in fam)
        {
            int xa = x0 + (int)((long)w * (top - 1 - f.Hi) / top);
            int xb = x0 + (int)((long)w * (top - f.Lo) / top);
            var rr = new Rectangle(xa, y, Math.Max(Theme.S(24), xb - xa - Theme.S(1)), rowH - Theme.S(3));
            var c = RegisterCatalog.ColorOf(f.Bits);
            bool sel = f.Name == _reg.Name;
            Theme.FillRound(g, Theme.Alpha(c, sel ? 0.55 : 0.14), rr, Theme.S(4));
            Theme.DrawRound(g, sel ? Theme.Strong : Theme.Alpha(c, 0.8), rr, Theme.S(4), sel ? 2f : 1f);
            string full = $"{f.Name} {f.Hi}–{f.Lo}";
            if (Theme.Measure(full, F).Width + Theme.S(8) <= rr.Width)
                Theme.Text(g, full, F, sel ? Theme.Strong : Theme.Ink, rr, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            else
            {
                // barra estreita (AH, AL): nome dentro, bits do lado de fora a esquerda
                Theme.Text(g, f.Name, F, sel ? Theme.Strong : Theme.Ink, rr, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
                string bits = $"bits {f.Hi}–{f.Lo}";
                int bw = Theme.Measure(bits, F).Width;
                Theme.Text(g, bits, F, sel ? Theme.Ink : Theme.Mut, new Rectangle(rr.X - bw - Theme.S(8), rr.Y, bw + Theme.S(4), rr.Height));
            }
            y += rowH;
        }
        Theme.Text(g, "bit " + (top - 1).ToString(CultureInfo.InvariantCulture), F, Theme.Mut, x0, y + Theme.S(2));
        string zero = "bit 0";
        Theme.Text(g, zero, F, Theme.Mut, x0 + w - Theme.Measure(zero, F).Width, y + Theme.S(2));
    }

    private void Cells(Graphics g, int x0, int y, int w, (int Bit, string Name)[] cells, int topBit)
    {
        int n = cells.Length, cw = w / n;
        for (int i = 0; i < n; i++)
        {
            var (bit, name) = cells[i];
            bool on = _value is ulong v && ((v >> bit) & 1) == 1;
            var cr = new Rectangle(x0 + i * cw, y, cw - Theme.S(2), Theme.S(34));
            Theme.FillRound(g, on ? Theme.Alpha(Theme.Ok, 0.35) : Theme.Panel2, cr, Theme.S(3));
            Theme.Text(g, name, FB, on ? Theme.Strong : Theme.Ink, new Rectangle(cr.X, cr.Y + Theme.S(2), cr.Width, Theme.S(16)), TextFormatFlags.HorizontalCenter);
            Theme.Text(g, bit.ToString(CultureInfo.InvariantCulture) + (_value is ulong vv ? ":" + ((vv >> bit) & 1) : ""), F, on ? Theme.Strong : Theme.Mut,
                new Rectangle(cr.X, cr.Y + Theme.S(18), cr.Width, Theme.S(14)), TextFormatFlags.HorizontalCenter);
        }
        if (topBit == 5) return; // segunda fileira do MXCSR: o texto ja saiu na primeira
        Theme.Text(g, _value == null ? "número do bit (sem processo parado, só a posição)" : $"bit:valor · valor atual 0x{_value:X}", F, Theme.Mut, x0, y + Theme.S(42));
    }

    private void Flags(Graphics g, int x, int y, int w) =>
        Cells(g, x, y, w, [(11, "OF"), (10, "DF"), (9, "IF"), (8, "TF"), (7, "SF"), (6, "ZF"), (4, "AF"), (2, "PF"), (0, "CF")], 11);

    private void Mxcsr(Graphics g, int x, int y, int w)
    {
        Cells(g, x, y + Theme.S(62), w * 6 / 10, [(5, "PE"), (4, "UE"), (3, "OE"), (2, "ZE"), (1, "DE"), (0, "IE")], 5);
        Cells(g, x, y, w, [(15, "FZ"), (14, "RC1"), (13, "RC0"), (12, "PM"), (11, "UM"), (10, "OM"), (9, "ZM"), (8, "DM"), (7, "IM"), (6, "DAZ")], 15);
    }
}

/// <summary>Janela do mapa: busca, mapa interativo e painel de detalhe (bits, notas, ABI, valor atual).</summary>
public sealed class RegisterMapForm : Form
{
    private readonly RegisterMapView _map = new() { Dock = DockStyle.Fill };
    private readonly RegisterBits _bits = new() { Dock = DockStyle.Top };
    private readonly DocView _doc = new() { Dock = DockStyle.Fill };
    private readonly TextBox _search = new();
    private readonly Label _hint = new() { AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall };
    private Dictionary<string, long>? _values;
    private VectorRegisters? _vectors;

    public RegisterMapForm(Dictionary<string, long>? values, VectorRegisters? vectors = null)
    {
        Text = "asmdbg — mapa de registradores x86-64";
        BackColor = Theme.Bg;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        KeyPreview = true;
        StartPosition = FormStartPosition.CenterScreen;
        var area = Screen.PrimaryScreen?.WorkingArea ?? new Rectangle(0, 0, 1600, 1000);
        Size = new Size(Math.Min(area.Width, Theme.S(1720)), Math.Min(area.Height, Theme.S(1000)));
        using (var ico = typeof(MainForm).Assembly.GetManifestResourceStream("asmdbg.ico"))
            if (ico != null) Icon = new Icon(ico);
        HandleCreated += (_, _) => Theme.TitleBar(this);

        var top = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Panel, Padding = new Padding(Theme.S(10), Theme.S(6), Theme.S(10), Theme.S(6)), WrapContents = false };
        top.Controls.Add(new Label { Text = "Ir para:", AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall, Margin = new Padding(0, Theme.S(9), Theme.S(6), 0) });
        _search.PlaceholderText = "rax, r10w, ah, xmm7, st0…";
        top.Controls.Add(new Field(_search, Theme.S(220)));
        _hint.Margin = new Padding(Theme.S(12), Theme.S(9), 0, 0);
        top.Controls.Add(_hint);
        _search.KeyDown += (_, e) =>
        {
            if (e.KeyCode != Keys.Enter) return;
            e.SuppressKeyPress = true;
            if (RegisterCatalog.Find(_search.Text) is { } r) _map.Select(r.Name);
            else _hint.Text = $"\"{_search.Text.Trim()}\" não é um registrador do mapa (ex.: rax, r10w, ah, xmm7, k1, st0, cr3).";
        };
        _bits.Height = Theme.S(190);
        var detail = new Panel { BackColor = Theme.Panel };
        detail.Controls.Add(_doc);
        detail.Controls.Add(_bits);
        var body = new SideBySide(_map, detail, 420, "regmap_detail") { Dock = DockStyle.Fill };
        Controls.Add(body);
        Controls.Add(top);
        _map.SelectedChanged += ShowDetail;
        KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape && !_search.Focused) Close(); };
        SetValues(values, vectors);
        _map.LayoutNow();
        _map.Select("RAX");
    }

    public RegisterMapView Map => _map;
    public DocView Detail => _doc;

    /// <summary>Registradores do processo parado (nomes do gdb: rax, eflags…) e os vetoriais; null = sem processo.</summary>
    public void SetValues(Dictionary<string, long>? values, VectorRegisters? vectors = null)
    {
        _values = values;
        _vectors = vectors;
        _map.SetVectors(vectors);
        _hint.Text = values == null
            ? "Passe o mouse para ver a família; clique para os detalhes. Sem processo parado: os valores aparecem quando o programa para."
            : "Passe o mouse para ver a família; clique para os detalhes. Valores do processo parado.";
        if (_map.Selected != null) ShowDetail(_map.Selected);
    }

    private ulong? ValueOf(RegInfo r) =>
        r.Kind == RegKind.Mask ? _vectors?.Mask(r.Name)
        : _values != null && RegisterCatalog.GdbName(r) is string n && _values.TryGetValue(n, out long v) ? unchecked((ulong)v) : null;

    /// <summary>O valor com todos os algarismos. Sem a largura pedida, diz por que e mostra os bits que se conhece.</summary>
    private List<DocBlock> VectorBlocks(RegInfo r)
    {
        int n = int.Parse(r.Parent[3..], CultureInfo.InvariantCulture);
        var blocks = new List<DocBlock>();
        var value = _vectors?.Widest(n, r.Bits);
        if (value?.Bits != r.Bits)
            blocks.Add(new DocBlock(VectorRegisters.Missing(_vectors, r.Name, n, r.Bits), Theme.UiSmall, Theme.Mut, SpaceBefore: 8));
        if (value == null) return blocks;
        string title = value.Bits == r.Bits ? "Valor agora: " : $"Bits {value.Bits - 1}–0 agora ({(value.Bits == 256 ? "YMM" : "XMM")}{n}): ";
        blocks.Add(new DocBlock(title + value.Hex, Theme.UiBold, Theme.Ok, SpaceBefore: 8));
        foreach (var (type, elements) in value.Readings())
            blocks.Add(new DocBlock($"{type}: " + string.Join("  ", elements.Select((e, i) => $"[{i}] {e}")), Theme.UiSmall, Theme.Ink, SpaceBefore: 3));
        blocks.Add(new DocBlock("[0] é o elemento dos bits baixos.", Theme.UiSmall, Theme.Mut, SpaceBefore: 3));
        return blocks;
    }

    private void ShowDetail(string name)
    {
        var r = RegisterCatalog.Find(name);
        if (r == null) return;
        ulong? parent = ValueOf(r);
        _bits.Set(r, parent);
        var c = RegisterCatalog.ColorOf(r.Bits);
        var blocks = new List<DocBlock>
        {
            new(r.Name, Theme.Big, c),
            new(r.Title, Theme.UiBold, Theme.Ink, SpaceBefore: 2),
            new(r.IsParent ? $"{r.Bits} bits" : $"{r.Bits} bits · bits {r.Hi}–{r.Lo} de {r.Parent}", Theme.UiSmall, Theme.Mut, SpaceBefore: 2),
        };
        if (parent is ulong pv)
        {
            ulong s = RegisterCatalog.Slice(r, pv);
            string dec = r.Bits <= 64 ? $" = {s.ToString(CultureInfo.InvariantCulture)}" + (r.Bits < 64 && (s >> (r.Bits - 1)) == 1 ? $" (com sinal: {(long)s - (1L << r.Bits)})" : r.Bits == 64 && (long)s < 0 ? $" (com sinal: {(long)s})" : "") : "";
            blocks.Add(new DocBlock($"Valor agora: 0x{s.ToString("X" + Math.Max(1, r.Bits / 4), CultureInfo.InvariantCulture)}{dec}", Theme.UiBold, Theme.Ok, SpaceBefore: 8));
        }
        else if (r.Kind == RegKind.Vector)
            blocks.AddRange(VectorBlocks(r));
        else if (r.Kind == RegKind.Mask)
            blocks.Add(new DocBlock(VectorRegisters.Missing(_vectors, r.Name, 0, 512), Theme.UiSmall, Theme.Mut, SpaceBefore: 8));
        else if (RegisterCatalog.GdbName(r) != null)
            blocks.Add(new DocBlock("Valor: aparece aqui quando o programa estiver parado no depurador.", Theme.UiSmall, Theme.Mut, SpaceBefore: 8));
        foreach (var note in r.Notes) blocks.Add(new DocBlock("• " + note, Theme.Ui, Theme.Ink, SpaceBefore: 6));
        if (RegisterCatalog.AbiOf(r) is var (win, sysv))
            blocks.Add(new DocBlock($"Win64: {win}{Environment.NewLine}SysV: {sysv}", Theme.UiSmall, Theme.Ink, SpaceBefore: 10, Boxed: true, BoxTitle: "Convenção de chamada (" + r.Parent + ")"));
        var fam = RegisterCatalog.Family(r.Name);
        if (fam.Count > 1)
            blocks.Add(new DocBlock("Mesma família (mesmos bits): " + string.Join(" · ", fam.Select(f => f.Name)), Theme.UiSmall, Theme.Mut, SpaceBefore: 10));
        _doc.SetBlocks(blocks);
    }
}
