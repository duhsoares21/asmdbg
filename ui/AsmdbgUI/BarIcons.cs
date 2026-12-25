using System.Drawing.Drawing2D;
using System.Globalization;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Icones da barra de acoes (docs/design/asmdbg Barra e Temas.html).</summary>
public enum BarIcon
{
    Menu, Focus, NewProject, Open, Executable, Analyze, Save, Build, Run, RunNoDebug, Record, Caret, Restart, Pause, Stop,
    RunSettings, BuildType, StepInto, StepOver, StepOut, InstructionInto, InstructionOver, Back, BackTo, Align, Attach,
    Registers, TimeFlow, DosScreen, Tools, Docs, More, Editor, Browser,
}

/// <summary>Desenho vetorial dos icones: grade 24x24, traco 1,75 com pontas redondas, na cor pedida.
/// Formato de cada parte: M/L/C/Z absolutos (caminho), "c cx cy raio", "r x y largura altura canto" e
/// "a cx cy raio inicio varredura" (graus). Parte comecada por "!" tambem e preenchida. Nos passos, ponto
/// embaixo = uma linha; traco embaixo = uma instrucao.</summary>
internal static class BarIcons
{
    private const float Grid = 24, Stroke = 1.75f;

    private static readonly Dictionary<BarIcon, string[]> Parts = new()
    {
        [BarIcon.Menu] = ["M4 7L20 7M4 12L20 12M4 17L20 17"],
        [BarIcon.Focus] = ["M4 9L4 4L9 4M15 4L20 4L20 9M20 15L20 20L15 20M9 20L4 20L4 15"],
        [BarIcon.NewProject] = ["M11 21L5 21L5 3L13 3L18 8L18 11M13 3L13 8L18 8M17.5 14L17.5 21M14 17.5L21 17.5"],
        [BarIcon.Open] = ["M3 19L3 5L9 5L11 8L19 8L19 11M3 19L6 11L22 11L19 19Z"],
        [BarIcon.Executable] = ["r 3 4 18 16 2", "M3 8.5L21 8.5", "!M10 11.5L15 14.25L10 17Z"],
        [BarIcon.Analyze] = ["c 10.5 10.5 6.5", "M15.5 15.5L21 21M7.5 10.7L9.8 13L13.6 8.4"],
        [BarIcon.Save] = ["M4 4L16 4L20 8L20 20L4 20ZM8 4L8 9L15 9L15 4M7 20L7 14L17 14L17 20"],
        [BarIcon.Build] = ["M9.5 8L14 3.5L20.5 10L16 14.5ZM12.7 11.3L4 20"],
        [BarIcon.Run] = ["!M7 4.5L19 12L7 19.5Z"],
        [BarIcon.RunNoDebug] = ["M7 4.5L19 12L7 19.5Z"],
        [BarIcon.Record] = ["c 12 12 8.5", "!c 12 12 4"],
        [BarIcon.Caret] = ["M8 10L12 14L16 10"],
        [BarIcon.Restart] = ["a 12 12 8 0 300", "M11.6 5.9L16 5.07L14.5 0.8"],
        [BarIcon.Pause] = ["!r 6.5 5 3.5 14 1", "!r 14 5 3.5 14 1"],
        [BarIcon.Stop] = ["!r 6 6 12 12 1.5"],
        [BarIcon.RunSettings] = ["M4 7L20 7M4 17L20 17", "!c 15 7 2.4", "!c 9 17 2.4"],
        [BarIcon.BuildType] = ["M12 4L21 9L12 14L3 9ZM3 14L12 19L21 14"],
        [BarIcon.StepInto] = ["M12 3L12 14M7.5 9.5L12 14L16.5 9.5", "!c 12 19.5 1.8"],
        [BarIcon.StepOver] = ["M4 13C5 5 17 4 19.5 12M20.6 6.4L19.5 12L14.2 10.4", "!c 12 18.5 1.8"],
        [BarIcon.StepOut] = ["M12 14L12 3M7.5 7.5L12 3L16.5 7.5", "!c 12 19.5 1.8"],
        [BarIcon.InstructionInto] = ["M12 3L12 14M7.5 9.5L12 14L16.5 9.5M6 19.5L18 19.5"],
        [BarIcon.InstructionOver] = ["M4 13C5 5 17 4 19.5 12M20.6 6.4L19.5 12L14.2 10.4M6 18.5L18 18.5"],
        [BarIcon.Back] = ["M20 13C19 5 7 4 4.5 12M3.4 6.4L4.5 12L9.8 10.4", "!c 12 18.5 1.8"],
        [BarIcon.BackTo] = ["M5 5L5 19", "!M19 5L8.5 12L19 19Z"],
        [BarIcon.Align] = ["M4 3L4 21", "r 8 5 12 5 1", "r 8 14 7 5 1"],
        [BarIcon.Attach] = ["M9 3L9 8M15 3L15 8M6 8L18 8L18 12C18 15.5 15.5 17.5 12 17.5C8.5 17.5 6 15.5 6 12ZM12 17.5L12 21.5"],
        [BarIcon.Registers] = ["r 6 6 12 12 2", "M9.5 2.5L9.5 6M14.5 2.5L14.5 6M9.5 18L9.5 21.5M14.5 18L14.5 21.5M2.5 9.5L6 9.5M2.5 14.5L6 14.5M18 9.5L21.5 9.5M18 14.5L21.5 14.5"],
        [BarIcon.TimeFlow] = ["M6 3L18 3M6 21L18 21M7.5 3C7.5 9.5 16.5 14.5 16.5 21M16.5 3C16.5 9.5 7.5 14.5 7.5 21"],
        [BarIcon.DosScreen] = ["r 3 4 18 13 2", "M8 21L16 21M7 8L10 10.5L7 13M12.5 13L16.5 13"],
        [BarIcon.Tools] = ["r 3 8 18 12 2", "M9 8L9 4L15 4L15 8M3 13L21 13M12 11.5L12 15"],
        [BarIcon.Docs] = ["M12 6C10 4 6 4 3 5L3 19C6 18 10 18 12 20C14 18 18 18 21 19L21 5C18 4 14 4 12 6ZM12 6L12 20"],
        [BarIcon.Editor] = ["M8 7L3 12L8 17M16 7L21 12L16 17M13.5 4.5L10.5 19.5"],
        [BarIcon.Browser] = ["c 12 12 9", "M3 12L21 12M12 3C7 8 7 16 12 21M12 3C17 8 17 16 12 21"],
        [BarIcon.More] = ["!c 5.5 12 1.7", "!c 12 12 1.7", "!c 18.5 12 1.7"],
    };

    private static readonly Dictionary<BarIcon, (GraphicsPath Line, GraphicsPath Fill)> Paths = [];

    public static void Draw(Graphics g, BarIcon icon, RectangleF box, Color color)
    {
        if (!Paths.TryGetValue(icon, out var p)) Paths[icon] = p = Build(Parts[icon]);
        var state = g.Save();
        g.SmoothingMode = SmoothingMode.AntiAlias;
        g.PixelOffsetMode = PixelOffsetMode.Half;
        g.TranslateTransform(box.X, box.Y);
        g.ScaleTransform(box.Width / Grid, box.Height / Grid);
        using (var pen = new Pen(color, Stroke) { StartCap = LineCap.Round, EndCap = LineCap.Round, LineJoin = LineJoin.Round })
            g.DrawPath(pen, p.Line);
        using (var brush = new SolidBrush(color)) g.FillPath(brush, p.Fill);
        g.Restore(state);
    }

    /// <summary>Area ocupada pelo icone na grade 24x24, sem a espessura do traco.</summary>
    internal static RectangleF Bounds(BarIcon icon) => Build(Parts[icon]).Line.GetBounds();

    private static (GraphicsPath Line, GraphicsPath Fill) Build(string[] parts)
    {
        GraphicsPath line = new(), fill = new(FillMode.Winding);
        foreach (string part in parts)
        {
            bool filled = part[0] == '!';
            using var p = Part(filled ? part[1..] : part);
            line.AddPath(p, false);
            if (filled) fill.AddPath(p, false);
        }
        return (line, fill);
    }

    private static GraphicsPath Part(string s)
    {
        float[] n = Regex.Matches(s, @"-?\d*\.?\d+").Select(m => float.Parse(m.Value, CultureInfo.InvariantCulture)).ToArray();
        switch (s[0])
        {
            case 'c':
            {
                var p = new GraphicsPath();
                p.AddEllipse(n[0] - n[2], n[1] - n[2], 2 * n[2], 2 * n[2]);
                return p;
            }
            case 'r':
                return Theme.Round(new RectangleF(n[0], n[1], n[2], n[3]), n[4]);
            case 'a':
            {
                var p = new GraphicsPath();
                p.AddArc(n[0] - n[2], n[1] - n[2], 2 * n[2], 2 * n[2], n[3], n[4]);
                return p;
            }
            default:
                return Outline(s, n);
        }
    }

    private static GraphicsPath Outline(string s, float[] n)
    {
        var p = new GraphicsPath();
        int i = 0;
        PointF at = default;
        PointF Next() => new(n[i++], n[i++]);
        foreach (char ch in s)
        {
            switch (ch)
            {
                case 'M': p.StartFigure(); at = Next(); break;
                case 'L': { var to = Next(); p.AddLine(at, to); at = to; break; }
                case 'C': { PointF a = Next(), b = Next(), to = Next(); p.AddBezier(at, a, b, to); at = to; break; }
                case 'Z': p.CloseFigure(); break;
            }
        }
        return p;
    }
}
