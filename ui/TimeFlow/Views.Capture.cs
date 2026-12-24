using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Globalization;
using System.Runtime.InteropServices;
using AsmdbgUI;
using static TimeFlow.TextWrap;

namespace TimeFlow;

internal static class TextWrap
{
    /// <summary>Texto que quebra em varias linhas dentro do retangulo (Theme.Text e de uma linha so).</summary>
    public static void Wrap(Graphics g, string s, Font f, Color c, Rectangle r, TextFormatFlags extra = 0) =>
        TextRenderer.DrawText(g, s, f, r, c, TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix | TextFormatFlags.NoPadding | extra);
}

/// <summary>Imagem da janela de um programa x86-64 (captura de fora do processo), ajustada ao painel sem distorcer,
/// com a defasagem "(−k)" quando a captura e de um frame anterior ao do cursor.</summary>
public sealed class CaptureView : Control
{
    private Bitmap? _image;
    private string _badge = "";
    private string _empty = "";
    private OverlayFrame _overlay = OverlayFrame.Empty;
    private List<OverlayPlaced> _placed = [];
    private Rectangle _dest;

    /// <summary>Clique na imagem (FX4e): o ponto relativo a imagem (0..1) e o ponto no controle.</summary>
    public event Action<double, double, Point>? ImageClicked;

    /// <summary>O overlay pintado sobre a captura (caixas ao lado, ligadas aos pontos clicados).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public OverlayFrame Overlay
    {
        get => _overlay;
        set { _overlay = value ?? OverlayFrame.Empty; Invalidate(); }
    }

    /// <summary>Onde ficaram as caixas e os pontos na ultima pintura.</summary>
    public IReadOnlyList<OverlayPlaced> Placed => _placed;

    /// <summary>Retangulo da imagem na ultima pintura (vazio sem imagem).</summary>
    public Rectangle ImageRect => _image == null ? Rectangle.Empty : _dest;

    /// <summary>Area em que a imagem cabe (sem a coluna das caixas do overlay): o tamanho a pedir da captura.</summary>
    public Size ImageArea => OverlayPainter.ImageArea(ClientSize, _overlay).Size;

    /// <summary>Ponto relativo a imagem (0..1) de um ponto do controle, ou null fora da imagem.</summary>
    public (double X, double Y)? ImagePoint(Point p)
    {
        var d = ImageRect;
        if (d.IsEmpty || !d.Contains(p)) return null;
        return ((p.X - d.Left + 0.5) / d.Width, (p.Y - d.Top + 0.5) / d.Height);
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        if (ImagePoint(e.Location) is { } n) ImageClicked?.Invoke(n.X, n.Y, e.Location);
    }

    public CaptureView()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Bg;
    }

    /// <summary>Largura e altura da ultima imagem (0 sem imagem), para os testes.</summary>
    public Size ImageSize => _image?.Size ?? Size.Empty;
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Badge { get => _badge; set { _badge = value; Invalidate(); } }

    /// <summary>Cor do pixel do meio da imagem (para os testes conferirem o frame mostrado).</summary>
    public Color CenterColor => _image == null ? Color.Empty : _image.GetPixel(_image.Width / 2, _image.Height / 2);

    /// <summary>Pixels BGRA (linha de cima primeiro) de width x height.</summary>
    public void SetImage(byte[] bgra, int width, int height)
    {
        if (width <= 0 || height <= 0 || bgra.Length < width * height * 4) { Clear(""); return; }
        if (_image == null || _image.Width != width || _image.Height != height)
        {
            _image?.Dispose();
            _image = new Bitmap(width, height, PixelFormat.Format32bppRgb);
        }
        var data = _image.LockBits(new Rectangle(0, 0, width, height), ImageLockMode.WriteOnly, PixelFormat.Format32bppRgb);
        try
        {
            for (int y = 0; y < height; y++) Marshal.Copy(bgra, y * width * 4, data.Scan0 + y * data.Stride, width * 4);
        }
        finally { _image.UnlockBits(data); }
        _empty = "";
        Invalidate();
    }

    /// <summary>Sem imagem: mostra o texto no meio.</summary>
    public void Clear(string text)
    {
        _image?.Dispose();
        _image = null;
        _placed = [];
        _empty = text;
        _badge = "";
        Invalidate();
    }

    protected override void Dispose(bool disposing)
    {
        if (disposing) _image?.Dispose();
        base.Dispose(disposing);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Bg);
        if (_image == null)
        {
            Wrap(g, _empty, Theme.UiSmall, Theme.Dim, new Rectangle(Theme.S(12), 0, Width - Theme.S(24), Height), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            return;
        }
        var area = OverlayPainter.ImageArea(ClientSize, _overlay);
        double scale = Math.Min((double)area.Width / _image.Width, (double)area.Height / _image.Height);
        int w = Math.Max(1, (int)(_image.Width * scale)), h = Math.Max(1, (int)(_image.Height * scale));
        var dest = new Rectangle(area.Left + (area.Width - w) / 2, area.Top + (area.Height - h) / 2, w, h);
        _dest = dest;
        g.InterpolationMode = scale >= 1 ? InterpolationMode.NearestNeighbor : InterpolationMode.HighQualityBilinear;
        g.PixelOffsetMode = PixelOffsetMode.Half;
        g.DrawImage(_image, dest);
        g.PixelOffsetMode = PixelOffsetMode.Default;
        _placed = OverlayPainter.Paint(g, ClientSize, dest, _overlay);
        if (_badge.Length > 0)
        {
            var sz = Theme.Measure(_badge, Theme.UiTiny);
            var r = new Rectangle(dest.Right - sz.Width - Theme.S(14), dest.Top + Theme.S(6), sz.Width + Theme.S(10), sz.Height + Theme.S(4));
            g.SmoothingMode = SmoothingMode.AntiAlias;
            Theme.FillRound(g, Theme.Alpha(Theme.Bg, 0.8), r, Theme.S(4));
            Theme.Text(g, _badge, Theme.UiTiny, Theme.Warn, r, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
        }
    }
}

/// <summary>Painel de dados (programas de console, sem janela): o diario de escritas em volta do cursor — o que o
/// programa escreveu logo antes e logo depois deste ponto, com o nome da variavel, o valor novo e a instrucao.</summary>
public sealed class DataView : Control
{
    private List<(DataWrite W, string Name, bool After)> _rows = [];
    private string _empty = "";

    public DataView()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel;
    }

    public IReadOnlyList<(DataWrite W, string Name, bool After)> Rows => _rows;
    public event Action<long>? WriteClicked;

    public void SetRows(List<(DataWrite W, string Name, bool After)> rows, string empty)
    {
        _rows = rows;
        _empty = empty;
        Invalidate();
    }

    private int RowH => Theme.S(34);

    /// <summary>Linha das escritas antes do cursor (as de depois vem abaixo de um separador).</summary>
    private int Top0 => Theme.S(6);

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        int y = Top0;
        bool sep = false;
        foreach (var row in _rows)
        {
            if (row.After && !sep) { y += Theme.S(14); sep = true; }
            if (e.Y >= y && e.Y < y + RowH) { WriteClicked?.Invoke(row.W.Tick); return; }
            y += RowH;
        }
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        if (_rows.Count == 0)
        {
            Wrap(g, _empty, Theme.UiSmall, Theme.Dim, new Rectangle(Theme.S(12), 0, Width - Theme.S(24), Height), TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            return;
        }
        int y = Top0, x = Theme.S(10), w = Width - Theme.S(20);
        bool sep = false;
        foreach (var (wr, name, after) in _rows)
        {
            if (after && !sep)
            {
                using (var pen = new Pen(Theme.Acc2)) g.DrawLine(pen, x, y + Theme.S(6), x + w, y + Theme.S(6));
                Theme.Text(g, "▲ antes · depois ▼", Theme.Micro, Theme.Acc2, new Rectangle(x, y - Theme.S(1), w, Theme.S(12)), TextFormatFlags.Right);
                y += Theme.S(14);
                sep = true;
            }
            if (y > Height) break;
            Color ink = after ? Theme.Mut : Theme.Ink;
            string value = FlowRecording.ValueText(wr.Hex);
            Theme.Text(g, $"{name} = {value}", Theme.Data, ink, new Rectangle(x, y, w, Theme.S(18)), TextFormatFlags.EndEllipsis);
            bool outside = wr.Origin == "outside";
            string where = outside ? $"⚠ {FlowRecording.OutsideTitle} (achada na pausa)" : $"{wr.Src}  {wr.Text}";
            Theme.Text(g, where, Theme.UiTiny, outside ? Theme.Warn : Theme.Dim, new Rectangle(x, y + Theme.S(17), w - Theme.S(70), Theme.S(14)), TextFormatFlags.EndEllipsis);
            Theme.Text(g, $"instr. {wr.Tick.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}", Theme.UiTiny, Theme.Dim,
                new Rectangle(x, y + Theme.S(17), w, Theme.S(14)), TextFormatFlags.Right);
            y += RowH;
        }
    }
}
