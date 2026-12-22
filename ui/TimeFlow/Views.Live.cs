using System.ComponentModel;
using System.Drawing.Drawing2D;
using AsmdbgUI;
using static TimeFlow.TextWrap;

namespace TimeFlow;

/// <summary>Janela ao vivo (mockup "antes", etapa 3): enquanto o programa x86-64 grava, a tela capturada (ou o aviso
/// de programa de console) a esquerda e, a direita, o estado da gravacao, as marcas e o que fazer. A revisao
/// completa (fluxo, codigo, estado) abre ao pausar.</summary>
public sealed class LivePanel : Control
{
    private readonly CaptureView _screen = new() { BackColor = Theme.Bg };
    private List<(string Text, Color Color, Font Font)> _lines = [];
    private List<string> _marks = [];
    private double _ringFraction;
    private string _ringText = "";

    public LivePanel()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Bg;
        Controls.Add(_screen);
    }

    public CaptureView Screen => _screen;
    public IReadOnlyList<string> Marks => _marks;
    public string StatusText => string.Join("\n", _lines.Select(l => l.Text));

    /// <summary>Tamanho em que a captura e pedida ao nucleo (o da area da tela).</summary>
    public Size ScreenArea => _screen.Size;

    public void SetStatus(List<(string, Color, Font)> lines, double ringFraction, string ringText)
    {
        _lines = lines;
        _ringFraction = Math.Clamp(ringFraction, 0, 1);
        _ringText = ringText;
        Invalidate();
    }

    public void SetMarks(List<string> marks)
    {
        _marks = marks;
        Invalidate();
    }

    private Rectangle ScreenPane => new(Theme.S(8), Theme.S(8), (int)((Width - Theme.S(24)) * 0.58), Height - Theme.S(16));
    private Rectangle InfoPane { get { var s = ScreenPane; return new Rectangle(s.Right + Theme.S(8), s.Top, Width - s.Right - Theme.S(16), s.Height); } }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        var s = ScreenPane;
        int head = FlowPane.HeaderH;
        _screen.Bounds = new Rectangle(s.X + Theme.S(2), s.Y + head + 1, Math.Max(1, s.Width - Theme.S(4)), Math.Max(1, s.Height - head - Theme.S(3)));
    }

    private static void PaneFrame(Graphics g, Rectangle r, string title, string chip)
    {
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Theme.FillRound(g, Theme.Panel, r, Theme.S(6));
        Theme.DrawRound(g, Theme.Line, r, Theme.S(6));
        g.SmoothingMode = SmoothingMode.None;
        int head = FlowPane.HeaderH;
        using (var pen = new Pen(Theme.Line)) g.DrawLine(pen, r.X + 1, r.Y + head, r.Right - 2, r.Y + head);
        int cy = r.Y + (head - Theme.Measure("A", Theme.Title).Height) / 2;
        Theme.Spaced(g, title, Theme.Title, Theme.Ink, r.X + Theme.S(10), cy, 0.14, r.Right - Theme.S(10));
        if (chip.Length > 0)
        {
            var sz = Theme.Measure(chip, Theme.UiTiny);
            Theme.Text(g, chip, Theme.UiTiny, Theme.Mut, r.Right - sz.Width - Theme.S(12), r.Y + (head - sz.Height) / 2);
        }
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Bg);
        PaneFrame(g, ScreenPane, "TELA", "ao vivo");
        var info = InfoPane;
        PaneFrame(g, info, "GRAVANDO", "");
        int x = info.X + Theme.S(12), y = info.Y + FlowPane.HeaderH + Theme.S(10), w = info.Width - Theme.S(24);
        foreach (var (text, color, font) in _lines)
        {
            int h = Theme.Measure("Ag", font).Height + Theme.S(4);
            Theme.Text(g, text, font, color, new Rectangle(x, y, w, h), TextFormatFlags.EndEllipsis);
            y += h;
        }
        y += Theme.S(8);
        Theme.Text(g, "ANEL", Theme.Micro, Theme.Dim, x, y);
        y += Theme.S(16);
        var bar = new Rectangle(x, y, w, Theme.S(10));
        g.SmoothingMode = SmoothingMode.AntiAlias;
        Theme.FillRound(g, Theme.Bg, bar, Theme.S(4));
        if (_ringFraction > 0)
            Theme.FillRound(g, Theme.Acc2, new Rectangle(bar.X, bar.Y, Math.Max(Theme.S(6), (int)(bar.Width * _ringFraction)), bar.Height), Theme.S(4));
        y += Theme.S(14);
        Wrap(g, _ringText, Theme.UiTiny, Theme.Mut, new Rectangle(x, y, w, Theme.S(32)));
        y += Theme.S(36);
        Theme.Text(g, "MARCAS", Theme.Micro, Theme.Dim, x, y);
        y += Theme.S(16);
        if (_marks.Count == 0)
            Wrap(g, "nenhuma ainda · ⚑ Marcar (M, ou Ctrl+Alt+M com o programa em foco) põe uma marca no frame atual",
                Theme.UiTiny, Theme.Dim, new Rectangle(x, y, w, Theme.S(48)));
        foreach (var m in _marks.TakeLast(8))
        {
            Theme.Text(g, "⚑ " + m, Theme.UiSmall, Theme.Num, new Rectangle(x, y, w, Theme.S(20)), TextFormatFlags.EndEllipsis);
            y += Theme.S(20);
        }
        var hint = new Rectangle(x, info.Bottom - Theme.S(64), w, Theme.S(56));
        Wrap(g, "Durante a gravação a janela só acompanha; ❚❚ Pausar e revisar (F6) para o programa no topo do frame e abre a revisão (fluxo, código, estado). ■ Parar encerra o programa e abre o que foi gravado.",
            Theme.UiTiny, Theme.Dim, hint);
    }
}
