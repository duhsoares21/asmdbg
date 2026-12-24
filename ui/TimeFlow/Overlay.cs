using System.ComponentModel;
using System.Drawing.Drawing2D;
using System.Globalization;
using System.Text.Json;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Um grupo do overlay da tela (FX4e): um simbolo fixado no Estado (o nome do grupo), outros que o usuario juntou
/// a ele e o ponto que ele clicou na captura para dizer a que objeto da imagem os valores se referem. O ponto e relativo a
/// imagem (0..1) e fica fixo: nao segue o objeto. Sem ponto (X &lt; 0) o grupo nao aparece no overlay.</summary>
public sealed class OverlayGroup
{
    public string Name { get; set; } = "";
    public double X { get; set; } = -1;
    public double Y { get; set; } = -1;
    public List<string> Members { get; set; } = [];

    [System.Text.Json.Serialization.JsonIgnore]
    public bool HasPoint => X >= 0 && Y >= 0;
}

/// <summary>O estado da janela que acompanha a gravacao (FX4e): simbolos fixados no Estado, os grupos do overlay e as
/// camadas ligadas. Vai no .tflow (pedaco VIEW, Salvar…) e por programa em ViewStore, para a proxima gravacao do mesmo
/// programa ja abrir com ele.</summary>
public sealed class ViewState
{
    public List<string> Pinned { get; set; } = [];
    public List<OverlayGroup> Groups { get; set; } = [];
    public bool Values { get; set; } = true;
    public bool Changes { get; set; } = true;
    public bool Trail { get; set; } = true;
    public bool Ghost { get; set; } = true;

    private static readonly JsonSerializerOptions Json = new() { PropertyNamingPolicy = JsonNamingPolicy.CamelCase };

    public string ToJson() => JsonSerializer.Serialize(this, Json);

    /// <summary>Le o texto guardado; null se vazio ou invalido.</summary>
    public static ViewState? FromJson(string? text)
    {
        if (string.IsNullOrWhiteSpace(text)) return null;
        try { return JsonSerializer.Deserialize<ViewState>(text, Json); }
        catch (JsonException) { return null; }
    }

    public bool IsEmpty => Pinned.Count == 0 && Groups.Count == 0;

    /// <summary>O grupo em que o simbolo esta (como nome ou como membro), ou null.</summary>
    public OverlayGroup? GroupOf(string spec) => Groups.FirstOrDefault(g => g.Name == spec || g.Members.Contains(spec));

    /// <summary>Poe o ponto do grupo do simbolo (cria o grupo dele se ainda nao tem).</summary>
    public OverlayGroup SetPoint(string spec, double x, double y)
    {
        var g = GroupOf(spec);
        if (g == null) { g = new OverlayGroup { Name = spec }; Groups.Add(g); }
        g.X = Math.Clamp(x, 0, 1);
        g.Y = Math.Clamp(y, 0, 1);
        return g;
    }

    /// <summary>Junta o simbolo ao grupo `target` (sai do grupo em que estava; um grupo dele sem outros membros some).</summary>
    public void Join(string spec, OverlayGroup target)
    {
        if (target.Name == spec || target.Members.Contains(spec)) return;
        Leave(spec);
        target.Members.Add(spec);
    }

    /// <summary>Tira o simbolo do grupo em que esta: se era o nome, o primeiro membro vira o nome (mesmo ponto).</summary>
    public void Leave(string spec)
    {
        var g = GroupOf(spec);
        if (g == null) return;
        if (g.Members.Remove(spec)) return;
        if (g.Members.Count == 0) { Groups.Remove(g); return; }
        g.Name = g.Members[0];
        g.Members.RemoveAt(0);
    }

    public void RemoveGroup(OverlayGroup g) => Groups.Remove(g);
}

/// <summary>Estados da janela por programa (o executavel gravado), num arquivo proprio ao lado das preferencias:
/// %LOCALAPPDATA%\asmdbg\timeflow-views.json, ou, quando ASMDBG_UI_SETTINGS aponta outro arquivo (testes), ao lado
/// dele. Lido e regravado a cada mudanca (o asmdbg e outro TimeFlow podem estar abertos).</summary>
public static class ViewStore
{
    public static string StorePath
    {
        get
        {
            if (Environment.GetEnvironmentVariable("ASMDBG_UI_SETTINGS") is { Length: > 0 } settings)
                return settings + ".timeflow-views.json";
            return Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "asmdbg", "timeflow-views.json");
        }
    }

    private static string Key(string program) => Path.GetFullPath(program).ToLowerInvariant();

    private static JsonObject Read()
    {
        try { return File.Exists(StorePath) && JsonNode.Parse(File.ReadAllText(StorePath)) is JsonObject o ? o : []; }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException) { return []; }
    }

    public static ViewState? Load(string program)
    {
        if (program.Length == 0) return null;
        return Read()[Key(program)] is JsonNode n ? ViewState.FromJson(n.ToJsonString()) : null;
    }

    public static void Save(string program, ViewState state)
    {
        if (program.Length == 0) return;
        var all = Read();
        all[Key(program)] = JsonNode.Parse(state.ToJson());
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(StorePath)!);
            File.WriteAllText(StorePath, all.ToJsonString(new JsonSerializerOptions { WriteIndented = true }));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
    }
}

/// <summary>Uma linha de uma caixa do overlay: o simbolo, o valor no cursor, se mudou neste frame, o valor de B (fantasma)
/// e a serie do valor ate o cursor (rastro).</summary>
public sealed record OverlayLine(string Name, string Value, bool Changed, string? Ghost, bool GhostDiffers, IReadOnlyList<double> Trail);

/// <summary>Uma caixa do overlay: um grupo com ponto, as linhas e a cor.</summary>
public sealed record OverlayBox(string Group, double X, double Y, IReadOnlyList<OverlayLine> Lines, Color Color);

/// <summary>O que o overlay mostra numa captura: as caixas dos grupos, as variaveis que mudaram neste frame sem estar num
/// grupo (camada \"mudanças\") e o aviso de que a imagem e de uma captura anterior ao ponto.</summary>
public sealed record OverlayFrame(IReadOnlyList<OverlayBox> Boxes, IReadOnlyList<OverlayLine> Loose, string Note, bool Values, bool Changes, bool Trail)
{
    public static readonly OverlayFrame Empty = new([], [], "", true, true, true);

    public static readonly Color[] Palette = [Theme.Acc2, Theme.Num, Theme.Ok, Theme.Lab, Theme.Warn, Theme.Str];

    public const int TrailPoints = 32;

    /// <summary>Monta o overlay de um lado: cada grupo com ponto vira uma caixa com os valores dos seus simbolos (as linhas
    /// do Estado, ja com os valores do cursor); `useB` = valores do lado B (a captura de B); `ghost` = o valor do outro lado
    /// ao lado (so comparando). Mudou = alguma escrita no frame do cursor [frameFrom, cursor].</summary>
    public static OverlayFrame Build(ViewState view, IReadOnlyList<StateRow> rows, Func<StateRow, string> specOf, long frameFrom, long cursor,
        bool useB, bool ghost, string note)
    {
        var bySpec = new Dictionary<string, StateRow>(StringComparer.Ordinal);
        foreach (var r in rows) bySpec.TryAdd(specOf(r), r);
        OverlayLine Line(StateRow r)
        {
            string hex = useB ? r.HexB : r.HexA, other = useB ? r.HexA : r.HexB;
            bool changed = r.Changes?.Any(c => c.Tick + 1 > frameFrom && c.Tick < cursor) == true;
            string? g = ghost && other.Length > 0 ? FlowRecording.ValueText(other) : null;
            return new OverlayLine(r.Variable.Name, FlowRecording.ValueText(hex), changed, g, g != null && other != hex, Series(r, cursor));
        }
        var boxes = new List<OverlayBox>();
        int color = 0;
        var grouped = new HashSet<string>(StringComparer.Ordinal);
        foreach (var g in view.Groups)
        {
            var specs = new[] { g.Name }.Concat(g.Members).ToList();
            foreach (var s in specs) grouped.Add(s);
            Color c = Palette[color++ % Palette.Length];
            if (!g.HasPoint) continue;
            var lines = specs.Where(bySpec.ContainsKey).Select(s => Line(bySpec[s])).ToList();
            if (lines.Count > 0) boxes.Add(new OverlayBox(g.Name, g.X, g.Y, lines, c));
        }
        var loose = rows.Where(r => !grouped.Contains(specOf(r))).Select(Line).Where(l => l.Changed).Take(6).ToList();
        return new OverlayFrame(boxes, loose, note, view.Values, view.Changes, view.Trail);
    }

    /// <summary>A serie do valor (numeros de ate 8 bytes) nas ultimas mudancas ate o cursor, comecando pelo valor inicial.</summary>
    private static List<double> Series(StateRow r, long cursor)
    {
        var values = new List<double>();
        if (FlowRecording.Number(r.InitialHex) is ulong first && r.InitialHex.Length <= 16) values.Add(first);
        foreach (var c in r.Changes ?? [])
        {
            if (c.Tick >= cursor) break;
            if (FlowRecording.Number(c.Hex) is ulong v) values.Add(v);
        }
        return values.Count > TrailPoints ? values.GetRange(values.Count - TrailPoints, TrailPoints) : values;
    }
}

/// <summary>Onde o overlay ficou na ultima pintura (para cliques e para os testes): a imagem, cada caixa e o ponto dela.</summary>
public sealed record OverlayPlaced(string Group, Rectangle Box, Point Point);

/// <summary>Pinta o overlay: a imagem a esquerda e uma coluna de caixas a direita (\"ao lado da tela\"), cada caixa ligada
/// por uma linha ao ponto clicado na imagem. Sem coordenadas do programa: o ponto e o que o usuario indicou.</summary>
public static class OverlayPainter
{
    public static int ColumnWidth => Theme.S(176);

    /// <summary>Area da imagem dentro do controle: o controle inteiro, ou sem a coluna das caixas quando ha caixas.</summary>
    public static Rectangle ImageArea(Size client, OverlayFrame overlay) =>
        HasColumn(overlay) && client.Width > ColumnWidth + Theme.S(120)
            ? new Rectangle(0, 0, client.Width - ColumnWidth, client.Height)
            : new Rectangle(Point.Empty, client);

    private static bool HasColumn(OverlayFrame o) => (o.Values && o.Boxes.Count > 0) || (o.Changes && o.Loose.Count > 0);

    private static int LineH => Theme.S(16);

    private static int BoxHeight(OverlayBox b, OverlayFrame o) =>
        Theme.S(22) + b.Lines.Count * LineH + b.Lines.Count(l => l.Ghost != null) * LineH + (o.Trail && b.Lines.Any(l => l.Trail.Count > 1) ? Theme.S(22) : 0) + Theme.S(4);

    public static List<OverlayPlaced> Paint(Graphics g, Size client, Rectangle image, OverlayFrame o)
    {
        var placed = new List<OverlayPlaced>();
        g.SmoothingMode = SmoothingMode.AntiAlias;
        bool column = image.Width < client.Width;
        int colX = column ? image.Right + Theme.S(8) : image.Right - ColumnWidth - Theme.S(4);
        int colW = column ? client.Width - colX - Theme.S(6) : ColumnWidth;
        int y = Theme.S(6);
        if (o.Note.Length > 0)
        {
            var sz = TextRenderer.MeasureText(o.Note, Theme.UiTiny, new Size(image.Width - Theme.S(20), 999), TextFormatFlags.WordBreak);
            var r = new Rectangle(image.Left + Theme.S(6), image.Bottom - sz.Height - Theme.S(10), Math.Min(image.Width - Theme.S(12), sz.Width + Theme.S(10)), sz.Height + Theme.S(4));
            Theme.FillRound(g, Theme.Alpha(Theme.Bg, 0.85), r, Theme.S(4));
            TextRenderer.DrawText(g, o.Note, Theme.UiTiny, Rectangle.Inflate(r, -Theme.S(5), -Theme.S(2)), Theme.Warn, TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix);
        }
        if (o.Values)
        {
            // caixas na ordem do ponto (de cima para baixo), para as linhas nao se cruzarem
            foreach (var b in o.Boxes.OrderBy(b => b.Y))
            {
                int h = BoxHeight(b, o);
                var box = new Rectangle(colX, y, colW, h);
                var pt = new Point(image.Left + (int)Math.Round(b.X * image.Width), image.Top + (int)Math.Round(b.Y * image.Height));
                using (var pen = new Pen(Theme.Alpha(b.Color, 0.85), Theme.S(1)) { DashStyle = DashStyle.Dash })
                    g.DrawLine(pen, pt, new Point(column ? box.Left : box.Left, Math.Clamp(pt.Y, box.Top + Theme.S(8), box.Bottom - Theme.S(8))));
                using (var brush = new SolidBrush(Theme.Alpha(Theme.Bg, 0.7))) g.FillEllipse(brush, pt.X - Theme.S(7), pt.Y - Theme.S(7), Theme.S(14), Theme.S(14));
                using (var pen = new Pen(b.Color, Theme.S(2))) g.DrawEllipse(pen, pt.X - Theme.S(6), pt.Y - Theme.S(6), Theme.S(12), Theme.S(12));
                using (var brush = new SolidBrush(b.Color)) g.FillEllipse(brush, pt.X - Theme.S(2), pt.Y - Theme.S(2), Theme.S(4), Theme.S(4));
                PaintBox(g, box, b, o);
                placed.Add(new OverlayPlaced(b.Group, box, pt));
                y = box.Bottom + Theme.S(8);
            }
        }
        if (o.Changes && o.Loose.Count > 0)
        {
            int h = Theme.S(22) + o.Loose.Count * LineH + Theme.S(4);
            var box = new Rectangle(colX, y, colW, h);
            Theme.FillRound(g, Theme.Alpha(Theme.Panel2, 0.92), box, Theme.S(5));
            Theme.DrawRound(g, Theme.Alpha(Theme.Warn, 0.6), box, Theme.S(5));
            Theme.Text(g, "mudou neste frame", Theme.UiTiny, Theme.Warn, new Rectangle(box.Left + Theme.S(8), box.Top + Theme.S(3), box.Width - Theme.S(12), Theme.S(16)));
            int ly = box.Top + Theme.S(21);
            foreach (var l in o.Loose)
            {
                Theme.Text(g, $"{l.Name} = {l.Value}", Theme.UiTiny, Theme.Ink, new Rectangle(box.Left + Theme.S(8), ly, box.Width - Theme.S(12), LineH), TextFormatFlags.EndEllipsis | TextFormatFlags.VerticalCenter);
                ly += LineH;
            }
        }
        return placed;
    }

    private static void PaintBox(Graphics g, Rectangle box, OverlayBox b, OverlayFrame o)
    {
        Theme.FillRound(g, Theme.Alpha(Theme.Panel2, 0.92), box, Theme.S(5));
        Theme.DrawRound(g, b.Color, box, Theme.S(5));
        int x = box.Left + Theme.S(8), w = box.Width - Theme.S(14);
        Theme.Text(g, b.Group, Theme.UiTiny, Theme.Lab, new Rectangle(x, box.Top + Theme.S(3), w, Theme.S(16)), TextFormatFlags.EndEllipsis | TextFormatFlags.VerticalCenter);
        int y = box.Top + Theme.S(21);
        foreach (var l in b.Lines)
        {
            bool changed = o.Changes && l.Changed;
            string name = b.Lines.Count > 1 || l.Name != b.Group ? l.Name + " " : "";
            Theme.Text(g, (changed ? "● " : "") + name + l.Value, Theme.UiTiny, changed ? Theme.Num : Theme.Ink,
                new Rectangle(x, y, w, LineH), TextFormatFlags.EndEllipsis | TextFormatFlags.VerticalCenter);
            y += LineH;
            if (l.Ghost != null)
            {
                Theme.Text(g, $"  B {l.Ghost}", Theme.UiTiny, l.GhostDiffers ? Theme.Acc : Theme.Dim,
                    new Rectangle(x, y, w, LineH), TextFormatFlags.EndEllipsis | TextFormatFlags.VerticalCenter);
                y += LineH;
            }
        }
        if (o.Trail && b.Lines.FirstOrDefault(l => l.Trail.Count > 1) is { } trail)
            PaintTrail(g, new Rectangle(x, y + Theme.S(2), w, Theme.S(16)), trail.Trail, b.Color);
    }

    /// <summary>Rastro sem coordenadas: a serie do valor ao longo do tempo (as ultimas mudancas ate o cursor).</summary>
    private static void PaintTrail(Graphics g, Rectangle r, IReadOnlyList<double> values, Color c)
    {
        double min = values.Min(), max = values.Max(), span = max - min;
        var pts = new PointF[values.Count];
        for (int i = 0; i < values.Count; i++)
        {
            float px = r.Left + (values.Count == 1 ? 0 : (float)i * r.Width / (values.Count - 1));
            float py = span == 0 ? r.Top + r.Height / 2f : r.Bottom - (float)((values[i] - min) / span * r.Height);
            pts[i] = new PointF(px, py);
        }
        using var pen = new Pen(Theme.Alpha(c, 0.8), Theme.S(1));
        g.DrawLines(pen, pts);
        using var b = new SolidBrush(c);
        g.FillEllipse(b, pts[^1].X - Theme.S(2), pts[^1].Y - Theme.S(2), Theme.S(4), Theme.S(4));
    }
}

/// <summary>As camadas do overlay (mockup v3): valores fixados, mudanças, rastro e fantasma de B, como chips liga/desliga.</summary>
public sealed class LayerChips : Control
{
    public static readonly string[] Names = ["valores fixados", "mudanças", "rastro", "fantasma de B"];
    private readonly bool[] _on = [true, true, true, true];
    private readonly bool[] _enabled = [true, true, true, false];
    private readonly List<Rectangle> _boxes = [];
    private string _hint = "";

    public LayerChips()
    {
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel;
        Height = Theme.S(28);
        Cursor = Cursors.Hand;
    }

    public event Action<int, bool>? Toggled;

    public bool this[int i] => _on[i];

    /// <summary>Texto a direita dos chips (ex.: \"clique na imagem para ligar um valor a um objeto\").</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string Hint { get => _hint; set { _hint = value; Invalidate(); } }

    public void Set(int i, bool on, bool enabled = true)
    {
        _on[i] = on;
        _enabled[i] = enabled;
        Invalidate();
    }

    public bool IsEnabled(int i) => _enabled[i];

    /// <summary>Liga/desliga o chip i como um clique (testes).</summary>
    public void Toggle(int i)
    {
        if (!_enabled[i]) return;
        _on[i] = !_on[i];
        Invalidate();
        Toggled?.Invoke(i, _on[i]);
    }

    protected override void OnMouseUp(MouseEventArgs e)
    {
        base.OnMouseUp(e);
        for (int i = 0; i < _boxes.Count; i++)
            if (_boxes[i].Contains(e.Location)) { Toggle(i); return; }
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        _boxes.Clear();
        int x = Theme.S(8);
        for (int i = 0; i < Names.Length; i++)
        {
            var sz = Theme.Measure(Names[i], Theme.UiTiny);
            var r = new Rectangle(x, Theme.S(4), sz.Width + Theme.S(14), Theme.S(20));
            _boxes.Add(r);
            Color line = !_enabled[i] ? Theme.Line : _on[i] ? (i == 2 || i == 3 ? Theme.Acc : Theme.Acc2) : Theme.Line;
            if (_on[i] && _enabled[i]) Theme.FillRound(g, Theme.Alpha(line, 0.14), r, Theme.S(10));
            Theme.DrawRound(g, line, r, Theme.S(10));
            Theme.Text(g, Names[i], Theme.UiTiny, !_enabled[i] ? Theme.Dim : _on[i] ? Theme.Ink : Theme.Mut, r, TextFormatFlags.HorizontalCenter | TextFormatFlags.VerticalCenter);
            x = r.Right + Theme.S(6);
        }
        if (_hint.Length > 0 && x < Width - Theme.S(40))
            Theme.Text(g, _hint, Theme.UiTiny, Theme.Dim, new Rectangle(x + Theme.S(4), 0, Width - x - Theme.S(8), Height), TextFormatFlags.EndEllipsis | TextFormatFlags.VerticalCenter);
    }
}

internal static class OverlayText
{
    public static string Frames(long n) => n.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"));
}
