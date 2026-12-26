using System.Diagnostics;
using System.Drawing.Drawing2D;
using System.Drawing.Text;
using System.Runtime.InteropServices;
using System.Text.Json;

namespace AsmdbgUI;

/// <summary>Estado de execucao exibido pelo sol, pela pilula de estado e pela barra de status.</summary>
public enum RunState { None, Stopped, Running, Crash }

/// <summary>Visual aprovado "E · Outrun+Vetor" (docs/design/asmdbg Synthwave Layouts v2.html): tokens de cor (do tema
/// em uso, ver Palette) e fonte, escala de DPI, preferencias (tema/decoracao/movimento) e o relogio das animacoes.</summary>
internal static class Theme
{
    // ── tema: escolhido nas preferencias e carregado uma vez no Init; trocar vale na proxima abertura ──
    /// <summary>Tema em uso nesta execucao.</summary>
    public static Palette Current { get; private set; } = Palette.Synthwave;

    /// <summary>Troca as cores em uso. So o Init e os testes chamam: controles prontos guardam cores do tema.</summary>
    internal static void Use(Palette palette) => Current = palette;

    // ── tokens (mesmos nomes do CSS do mockup) ──
    public static Color Bg => Current.Bg;
    public static Color Panel => Current.Panel;
    public static Color Panel2 => Current.Panel2;
    public static Color Ink => Current.Ink;
    public static Color Mut => Current.Mut;
    public static Color Dim => Current.Dim;
    public static Color Line => Current.Line;
    public static Color Acc => Current.Acc;
    public static Color Acc2 => Current.Acc2;
    public static Color Hot => Current.Acc;
    public static Color Ok => Current.Ok;
    public static Color Warn => Current.Warn;
    public static Color Err => Current.Err;
    public static Color Num => Current.Num;
    public static Color Lab => Current.Lab;
    public static Color Str => Current.Str;
    public static Color Cur => Current.Cur;
    public static Color Sel => Current.Sel;
    public static Color Strong => Current.Strong;
    public static Color Tint => Current.Tint;
    /// <summary>Brilhos e gradientes de fundo (so no Synthwave).</summary>
    public static bool Neon => Current.Neon;
    /// <summary>Borda de linha de tabela: color-mix(--line 45%).</summary>
    public static Color RowLine => Mix(Panel, Line, 0.45f);

    public static Color Rgb(int v) => Color.FromArgb(255, (v >> 16) & 255, (v >> 8) & 255, v & 255);
    public static Color Alpha(Color c, double a) => Color.FromArgb((int)Math.Clamp(a * 255, 0, 255), c.R, c.G, c.B);
    public static Color Mix(Color a, Color b, float t) => Color.FromArgb(255,
        (int)(a.R + (b.R - a.R) * t), (int)(a.G + (b.G - a.G) * t), (int)(a.B + (b.B - a.B) * t));
    public static Color SevColor(string? severity) => severity switch
    {
        "error" => Err,
        "warning" => Warn,
        "info" or "note" or "hint" => Acc2,
        _ => Lab,
    };

    // ── escala (todos os tamanhos do mockup sao px a 96 dpi) ──
    public static float Scale { get; private set; } = 1f;
    public static int S(double px) => (int)Math.Round(px * Scale);
    public static float Sf(double px) => (float)(px * Scale);

    // ── fontes embutidas (OFL) ──
    private static readonly PrivateFontCollection MonoFonts = new(), OrbFonts = new(), OrbBlackFonts = new();
    private static FontFamily _mono = FontFamily.GenericMonospace, _monoSemi = FontFamily.GenericMonospace;
    private static FontFamily _orb = FontFamily.GenericSansSerif, _orbBlack = FontFamily.GenericSansSerif;
    public static bool FontsLoaded { get; private set; }

    public static Font Ui = null!, UiSmall = null!, UiTiny = null!, UiBold = null!;
    public static Font Code = null!, CodeSemi = null!, CodeBold = null!, CodeItalic = null!, Data = null!, DataBold = null!;
    public static Font Title = null!, TitleSmall = null!, TitleBig = null!, State = null!, Badge = null!, BarLabel = null!;
    public static Font Cell = null!, Micro = null!, Value = null!, Big = null!, Tree = null!, Icon = null!;
    /// <summary>Documentacao offline: texto corrido em Segoe UI (leitura longa), codigo em JetBrains Mono.</summary>
    public static Font DocText = null!, DocItalic = null!, DocBold = null!, DocH1 = null!, DocH2 = null!, DocH3 = null!;
    public static Font DocCode = null!, DocCodeBold = null!, DocCodeItalic = null!, DocCodeSemi = null!;
    public static FontFamily LogoFamily => _orbBlack;
    public static FontFamily MonoFamily => _mono;

    [DllImport("gdi32.dll")]
    private static extern IntPtr AddFontMemResourceEx(IntPtr pbFont, uint cbFont, IntPtr pdv, ref uint pcFonts);

    public static void Init(float dpi)
    {
        Scale = Math.Max(1f, dpi / 96f);
        LoadSettings();
        Use(Palette.Find(_settings.ThemeName));
        try
        {
            Load(MonoFonts, "JetBrainsMono-Regular.ttf", "JetBrainsMono-Bold.ttf", "JetBrainsMono-SemiBold.ttf", "JetBrainsMono-Italic.ttf");
            Load(OrbFonts, "Orbitron-Bold.ttf");
            Load(OrbBlackFonts, "Orbitron-Black.ttf");
            _mono = MonoFonts.Families.First(f => f.Name == "JetBrains Mono");
            _monoSemi = MonoFonts.Families.FirstOrDefault(f => f.Name == "JetBrains Mono SemiBold") ?? _mono;
            _orb = OrbFonts.Families[0];
            _orbBlack = OrbBlackFonts.Families[0];
            FontsLoaded = true;
        }
        catch (Exception ex) when (ex is IOException or InvalidOperationException or ArgumentException or ExternalException)
        {
            _mono = _monoSemi = new FontFamily("Consolas");
            _orb = _orbBlack = new FontFamily("Segoe UI");
        }
        Ui = F(_mono, 12.5);
        UiSmall = F(_mono, 11.5);
        UiTiny = F(_mono, 10.5);
        UiBold = F(_mono, 12.5, FontStyle.Bold);
        Code = F(_mono, 13);
        CodeSemi = F(_monoSemi, 13);
        CodeBold = F(_mono, 13, FontStyle.Bold);
        CodeItalic = F(_mono, 13, FontStyle.Italic);
        Data = F(_mono, 12);
        DataBold = F(_mono, 12, FontStyle.Bold);
        Title = F(_orb, 10.5, FontStyle.Bold);
        TitleSmall = F(_orb, 9.5, FontStyle.Bold);
        TitleBig = F(_orb, 16, FontStyle.Bold);
        State = F(_orb, 11, FontStyle.Bold);
        Badge = F(_mono, 10, FontStyle.Bold);
        BarLabel = F(_mono, 9.5);
        Cell = F(_mono, 11.5);
        Micro = F(_mono, 9);
        Value = F(_mono, 12.5);
        Big = F(_mono, 15, FontStyle.Bold);
        Tree = F(_mono, 12);
        var prose = new FontFamily("Segoe UI");
        DocText = F(prose, 14.5);
        DocItalic = F(prose, 14.5, FontStyle.Italic);
        DocBold = F(prose, 14.5, FontStyle.Bold);
        DocH1 = F(prose, 22, FontStyle.Bold);
        DocH2 = F(prose, 17.5, FontStyle.Bold);
        DocH3 = F(prose, 15.5, FontStyle.Bold);
        DocCode = F(_mono, 12.5);
        DocCodeBold = F(_mono, 12.5, FontStyle.Bold);
        DocCodeItalic = F(_mono, 12.5, FontStyle.Italic);
        DocCodeSemi = F(_monoSemi, 12.5);
        try { Icon = new Font("Segoe UI Symbol", Sf(13), FontStyle.Regular, GraphicsUnit.Pixel); }
        catch (ArgumentException) { Icon = Code; }
    }

    public static Font F(FontFamily fam, double px, FontStyle style = FontStyle.Regular)
    {
        if (!fam.IsStyleAvailable(style)) style = FontStyle.Regular;
        return new Font(fam, Sf(px), style, GraphicsUnit.Pixel);
    }

    public static Font Mono(double px, FontStyle style = FontStyle.Regular) => F(_mono, px, style);
    public static Font Orb(double px) => F(_orb, px, FontStyle.Bold);

    private static void Load(PrivateFontCollection pfc, params string[] names)
    {
        var asm = typeof(Theme).Assembly;
        foreach (var name in names)
        {
            using var s = asm.GetManifestResourceStream("Fonts." + name) ?? throw new IOException("fonte embutida ausente: " + name);
            var bytes = new byte[s.Length];
            s.ReadExactly(bytes);
            // a memoria fica viva ate o fim do processo (GDI+ e GDI leem dela)
            IntPtr p = Marshal.AllocCoTaskMem(bytes.Length);
            Marshal.Copy(bytes, 0, p, bytes.Length);
            pfc.AddMemoryFont(p, bytes.Length);
            uint n = 0;
            AddFontMemResourceEx(p, (uint)bytes.Length, IntPtr.Zero, ref n); // para o TextRenderer (GDI) achar pelo nome
        }
    }

    // ── preferencias: tema, decoracao e movimento ──
    private sealed class Settings
    {
        public string ThemeName { get; set; } = Palette.Synthwave.Id;
        public bool Decoration { get; set; } = true;
        public bool Motion { get; set; } = true;
        public Dictionary<string, int> Layout { get; set; } = [];
        public string DocsExampleLang { get; set; } = "c";
        public string NewProjectDir { get; set; } = "";
        public List<string> RecentProjects { get; set; } = [];
        public List<string> EditorFolders { get; set; } = [];   // CM6a: os recentes abertos por ultimo no Modo Editor
        public int DosSpeed { get; set; }            // X6: % da velocidade de um 8086 de 4,77 MHz; 0 = maxima
        public bool DosSound { get; set; } = true;   // X6: alto-falante do PC na Tela DOS
        public Dictionary<string, TimeFlowRecordOptions> TimeFlow { get; set; } = [];  // FX3b: opcoes do Gravar por projeto
        public Dictionary<string, ServerChoice> LanguageServers { get; set; } = [];             // CM6b: por ServerInfo.Key
        public List<string> TrustedFolders { get; set; } = [];                                  // CM6b: onde os servers podem rodar
        public Dictionary<string, string> BrowserAddresses { get; set; } = [];                  // CM6c: por pasta do Modo Editor
        public bool CheckUpdates { get; set; } = true;                                          // CM7c: so no programa do site
    }

    /// <summary>Comando ou desligamento escolhido para o language server de uma linguagem; null = automatico.</summary>
    public static ServerChoice? ServerChoiceOf(string key) => _settings.LanguageServers.GetValueOrDefault(key);

    public static void SetServerChoice(string key, ServerChoice choice)
    {
        if (choice is { Off: false, Command.Length: 0 }) _settings.LanguageServers.Remove(key);
        else _settings.LanguageServers[key] = choice;
        SaveSettings();
    }

    /// <summary>O usuario ja disse que confia nesta pasta ou numa acima dela.</summary>
    public static bool IsTrusted(string folder) => _settings.TrustedFolders.Any(t => PathOps.IsUnder(folder, t));

    public static void TrustFolder(string folder)
    {
        if (IsTrusted(folder)) return;
        _settings.TrustedFolders.Add(folder);
        SaveSettings();
    }

    /// <summary>Endereco que o botao Navegador abre nesta pasta, ou null se nao foi escolhido.</summary>
    public static string? BrowserAddress(string folder) => _settings.BrowserAddresses.GetValueOrDefault(FolderKey(folder));

    public static void SetBrowserAddress(string folder, string? address)
    {
        if (address == null) _settings.BrowserAddresses.Remove(FolderKey(folder));
        else _settings.BrowserAddresses[FolderKey(folder)] = address;
        SaveSettings();
    }

    /// <summary>Opcoes do Gravar (TimeFlow x86-64) do projeto `root`, ou null se ainda nao foram escolhidas.</summary>
    public static TimeFlowRecordOptions? TimeFlowOptions(string root) =>
        _settings.TimeFlow.TryGetValue(FolderKey(root), out var o) ? o : null;

    private static string FolderKey(string root) => Path.TrimEndingDirectorySeparator(Path.GetFullPath(root)).ToLowerInvariant();

    public static void SetTimeFlowOptions(string root, TimeFlowRecordOptions options)
    {
        _settings.TimeFlow[FolderKey(root)] = options;
        SaveSettings();
    }

    /// <summary>Velocidade do emulador DOS em % (0 = maxima); salva entre sessoes.</summary>
    public static int DosSpeed
    {
        get => _settings.DosSpeed is >= 1 and <= 1000 ? _settings.DosSpeed : 0;
        set { _settings.DosSpeed = value; SaveSettings(); }
    }

    /// <summary>Som do alto-falante do PC (canal 2 do PIT) na Tela DOS.</summary>
    public static bool DosSound
    {
        get => _settings.DosSound;
        set { _settings.DosSound = value; SaveSettings(); }
    }

    private static Settings _settings = new();
    private static string SettingsPath => Environment.GetEnvironmentVariable("ASMDBG_UI_SETTINGS") is { Length: > 0 } p ? p
        : Path.Combine(AppFolder.Root, "ui-settings.json");
    public static event Action? SettingsChanged;

    /// <summary>Tema escolhido para a proxima abertura; nesta execucao continua o Current.</summary>
    public static Palette Chosen
    {
        get => Palette.Find(_settings.ThemeName);
        set { _settings.ThemeName = value.Id; WriteSettings(); }
    }

    /// <summary>Sol, grade, estrelas, horizonte e tela de abertura: so existem no Synthwave.</summary>
    public static bool Decoration
    {
        get => Neon && _settings.Decoration;
        set { _settings.Decoration = value; SaveSettings(); SettingsChanged?.Invoke(); }
    }

    public static bool Motion
    {
        get => _settings.Motion;
        set { _settings.Motion = value; SaveSettings(); UpdateClock(); SettingsChanged?.Invoke(); }
    }

    /// <summary>Procurar versao nova uma vez por dia (no programa do site; o menu procura sempre).</summary>
    public static bool CheckUpdates
    {
        get => _settings.CheckUpdates;
        set { _settings.CheckUpdates = value; SaveSettings(); }
    }

    /// <summary>Projetos abertos por ultimo (pasta ou asmdbg.toml), o mais recente primeiro; ate 12.</summary>
    public static IReadOnlyList<string> RecentProjects => _settings.RecentProjects;

    /// <summary>O recente foi aberto por ultimo no Modo Editor (e volta a abrir nele).</summary>
    public static bool IsEditorFolder(string path) => _settings.EditorFolders.Contains(path, StringComparer.OrdinalIgnoreCase);

    public static void AddRecentProject(string path, bool editorMode = false)
    {
        string full = Path.GetFullPath(path);
        _settings.RecentProjects.RemoveAll(p => string.Equals(Path.GetFullPath(p), full, StringComparison.OrdinalIgnoreCase));
        _settings.RecentProjects.Insert(0, full);
        if (_settings.RecentProjects.Count > 12) _settings.RecentProjects.RemoveRange(12, _settings.RecentProjects.Count - 12);
        _settings.EditorFolders.RemoveAll(p => string.Equals(p, full, StringComparison.OrdinalIgnoreCase));
        if (editorMode) _settings.EditorFolders.Add(full);
        _settings.EditorFolders.RemoveAll(p => !_settings.RecentProjects.Contains(p, StringComparer.OrdinalIgnoreCase));
        SaveSettings();
    }

    public static void RemoveRecentProject(string path)
    {
        _settings.RecentProjects.RemoveAll(p => string.Equals(p, path, StringComparison.OrdinalIgnoreCase));
        _settings.EditorFolders.RemoveAll(p => string.Equals(p, path, StringComparison.OrdinalIgnoreCase));
        SaveSettings();
    }

    /// <summary>Ultima pasta mae usada no Novo projeto (vazia = Documentos).</summary>
    public static string NewProjectDir
    {
        get => _settings.NewProjectDir is { Length: > 0 } d ? d : Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
        set { _settings.NewProjectDir = value; SaveSettings(); }
    }

    /// <summary>Variante dos exemplos de chamada da documentacao ("c" ou "nasm"): vale para todas as
    /// paginas abertas e as seguintes, e fica salva.</summary>
    public static string DocsExampleLang
    {
        get => _settings.DocsExampleLang is "nasm" ? "nasm" : "c";
        set
        {
            string v = value == "nasm" ? "nasm" : "c";
            if (v == DocsExampleLang) return;
            _settings.DocsExampleLang = v;
            SaveSettings();
            ExampleLangChanged?.Invoke();
        }
    }

    public static event Action? ExampleLangChanged;

    public static int LayoutValue(string key, int fallback) => _settings.Layout.TryGetValue(key, out int v) ? v : fallback;
    public static void SetLayoutValue(string key, int value) { _settings.Layout[key] = value; }
    /// <summary>Grava as preferencias. O tema fica o do arquivo: outra janela do asmdbg pode te-lo trocado.</summary>
    public static void SaveSettings()
    {
        if (ReadSettings() is { } saved) _settings.ThemeName = saved.ThemeName;
        WriteSettings();
    }

    private static void WriteSettings()
    {
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(SettingsPath)!);
            File.WriteAllText(SettingsPath, JsonSerializer.Serialize(_settings));
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
    }

    private static void LoadSettings()
    {
        if (File.Exists(SettingsPath)) _settings = ReadSettings() ?? new();
        else _settings.Motion = SystemInformation.UIEffectsEnabled;
        _settings.Layout ??= [];
    }

    /// <summary>As preferencias do disco, ou null se nao ha arquivo legivel.</summary>
    private static Settings? ReadSettings()
    {
        try { return File.Exists(SettingsPath) ? JsonSerializer.Deserialize<Settings>(File.ReadAllText(SettingsPath)) : null; }
        catch (Exception ex) when (ex is IOException or JsonException or UnauthorizedAccessException) { return null; }
    }

    // ── relogio das animacoes: um timer para a janela toda, parado com "movimento" desligado ──
    private static readonly System.Windows.Forms.Timer Clock = new() { Interval = 33 };
    private static readonly Stopwatch Watch = Stopwatch.StartNew();
    private static event Action? TickHandlers;
    /// <summary>Segundos desde o inicio (base de todas as animacoes).</summary>
    public static double Time => Watch.Elapsed.TotalSeconds;

    public static void OnTick(Action a) { TickHandlers += a; UpdateClock(); }
    public static void OffTick(Action a) { TickHandlers -= a; }

    private static bool _paused;

    /// <summary>Janela minimizada: para o relogio (nada a desenhar).</summary>
    public static void SetPaused(bool paused) { _paused = paused; UpdateClock(); }

    private static void UpdateClock()
    {
        Clock.Enabled = _settings.Motion && !_paused;
    }

    static Theme() { Clock.Tick += (_, _) => TickHandlers?.Invoke(); }

    // ── desenho ──
    public static GraphicsPath Round(RectangleF r, float radius)
    {
        var p = new GraphicsPath();
        float d = Math.Min(radius * 2, Math.Min(r.Width, r.Height));
        if (d <= 0.5f) { p.AddRectangle(r); return p; }
        p.AddArc(r.X, r.Y, d, d, 180, 90);
        p.AddArc(r.Right - d, r.Y, d, d, 270, 90);
        p.AddArc(r.Right - d, r.Bottom - d, d, d, 0, 90);
        p.AddArc(r.X, r.Bottom - d, d, d, 90, 90);
        p.CloseFigure();
        return p;
    }

    public static void FillRound(Graphics g, Color c, RectangleF r, float radius)
    {
        using var p = Round(r, radius);
        using var b = new SolidBrush(c);
        g.FillPath(b, p);
    }

    public static void DrawRound(Graphics g, Color c, RectangleF r, float radius, float width = 1f)
    {
        using var p = Round(r, radius);
        using var pen = new Pen(c, width);
        g.DrawPath(pen, p);
    }

    /// <summary>Brilho externo (box-shadow/drop-shadow aproximado por contornos concentricos); so no Synthwave.</summary>
    public static void Glow(Graphics g, Color c, RectangleF r, float radius, float spread, double strength = 0.35)
    {
        if (!Neon) return;
        int steps = Math.Max(2, (int)(spread / Sf(2)));
        for (int i = steps; i >= 1; i--)
        {
            float k = spread * i / steps;
            var rr = RectangleF.Inflate(r, k, k);
            using var p = Round(rr, radius + k);
            using var pen = new Pen(Alpha(c, strength * (1 - (double)i / (steps + 1)) / steps * 2.2), Sf(2));
            g.DrawPath(pen, p);
        }
    }

    /// <summary>Brilho interno (inset box-shadow); so no Synthwave.</summary>
    public static void InnerGlow(Graphics g, Color c, RectangleF r, float radius, float spread, double strength = 0.35)
    {
        if (!Neon) return;
        int steps = Math.Max(2, (int)(spread / Sf(2)));
        for (int i = 0; i < steps; i++)
        {
            float k = spread * i / steps + Sf(1);
            var rr = RectangleF.Inflate(r, -k, -k);
            if (rr.Width <= 0 || rr.Height <= 0) break;
            using var p = Round(rr, Math.Max(0, radius - k));
            using var pen = new Pen(Alpha(c, strength * (1 - (double)i / steps) / steps * 2), Sf(2));
            g.DrawPath(pen, p);
        }
    }

    public const TextFormatFlags TextFlags = TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix | TextFormatFlags.SingleLine;

    public static Size Measure(string s, Font f) =>
        s.Length == 0 ? Size.Empty : TextRenderer.MeasureText(s, f, new Size(int.MaxValue, int.MaxValue), TextFlags);

    public static void Text(Graphics g, string s, Font f, Color c, int x, int y) =>
        TextRenderer.DrawText(g, s, f, new Point(x, y), c, TextFlags);

    public static void Text(Graphics g, string s, Font f, Color c, Rectangle r, TextFormatFlags extra = TextFormatFlags.VerticalCenter) =>
        TextRenderer.DrawText(g, s, f, r, c, TextFlags | TextFormatFlags.EndEllipsis | extra);

    /// <summary>Texto com letter-spacing (titulos em Orbitron caixa-alta).</summary>
    public static int SpacedWidth(string s, Font f, double em)
    {
        int w = 0, sp = (int)Math.Round(f.Size * em);
        foreach (char ch in s) w += Measure(ch.ToString(), GlyphFont(ch, f)).Width + sp;
        return Math.Max(0, w - sp);
    }

    public static int Spaced(Graphics g, string s, Font f, Color c, int x, int y, double em, int maxRight = int.MaxValue)
    {
        int sp = (int)Math.Round(f.Size * em);
        foreach (char ch in s)
        {
            var cf = GlyphFont(ch, f);
            int w = Measure(ch.ToString(), cf).Width;
            if (x + w > maxRight) break;
            Text(g, ch.ToString(), cf, c, x, y + (cf == f ? 0 : (Measure("A", f).Height - Measure("A", cf).Height) / 2));
            x += w + sp;
        }
        return x - sp;
    }

    private static readonly Dictionary<float, Font> MonoBySize = [];

    /// <summary>Orbitron nao tem ·, ●, ■, □: esses caracteres saem na JetBrains Mono do mesmo tamanho.</summary>
    private static Font GlyphFont(char ch, Font f)
    {
        if (ch is not ('·' or '●' or '■' or '□' or '✓' or '✗') || f.FontFamily.Name != _orb.Name) return f;
        if (!MonoBySize.TryGetValue(f.Size, out var m))
        {
            m = new Font(_mono, f.Size, FontStyle.Bold, GraphicsUnit.Pixel);
            MonoBySize[f.Size] = m;
        }
        return m;
    }

    public static void Dashed(Graphics g, Color c, RectangleF r, float radius)
    {
        using var p = Round(r, radius);
        using var pen = new Pen(c, 1f) { DashStyle = DashStyle.Dash };
        g.DrawPath(pen, p);
    }

    /// <summary>Menu de contexto nas cores do tema (fonte da UI, desabilitado em --mut).</summary>
    public static ContextMenuStrip MakeMenu() =>
        new() { Renderer = new MenuRenderer(), BackColor = Panel2, ForeColor = Ink, Font = UiSmall, ShowImageMargin = false };

    private sealed class MenuRenderer() : ToolStripProfessionalRenderer(new MenuColors())
    {
        protected override void OnRenderItemText(ToolStripItemTextRenderEventArgs e)
        {
            e.TextColor = !e.Item.Enabled ? Alpha(Mut, 0.7) : e.Item.Selected ? Strong : Ink;
            base.OnRenderItemText(e);
        }

        // fundo do item pintado aqui: o ProfessionalRenderer usa o gradiente claro do Windows no hover
        // (179,215,243), que com o texto claro do tema ficava ilegivel
        protected override void OnRenderMenuItemBackground(ToolStripItemRenderEventArgs e)
        {
            if (!e.Item.Selected || !e.Item.Enabled) return;
            var r = new Rectangle(S(2), 0, e.Item.Width - S(4), e.Item.Height - 1);
            using (var b = new SolidBrush(Current.MenuHover)) e.Graphics.FillRectangle(b, r);
            using var pen = new Pen(Acc);
            e.Graphics.DrawRectangle(pen, r);
        }

        protected override void OnRenderSeparator(ToolStripSeparatorRenderEventArgs e)
        {
            int y = e.Item.Height / 2;
            using var pen = new Pen(Line);
            e.Graphics.DrawLine(pen, S(6), y, e.Item.Width - S(6), y);
        }
    }

    private sealed class MenuColors : ProfessionalColorTable
    {
        public override Color MenuItemSelected => Mix(Panel2, Acc2, 0.18f);
        public override Color MenuItemBorder => Acc2;
        public override Color MenuBorder => Line;
        public override Color ToolStripDropDownBackground => Panel2;
        public override Color ImageMarginGradientBegin => Panel2;
        public override Color ImageMarginGradientMiddle => Panel2;
        public override Color ImageMarginGradientEnd => Panel2;
    }

    /// <summary>ToolTip nas cores do tema.</summary>
    public static ToolTip MakeToolTip()
    {
        var tip = new ToolTip { OwnerDraw = true, AutoPopDelay = 20000, InitialDelay = 350, ReshowDelay = 100 };
        tip.Popup += (_, e) =>
        {
            string text = e.AssociatedControl == null ? "" : tip.GetToolTip(e.AssociatedControl) ?? "";
            var sz = TextRenderer.MeasureText(text, UiSmall, new Size(S(560), int.MaxValue), TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix);
            e.ToolTipSize = new Size(sz.Width + S(20), sz.Height + S(12));
        };
        tip.Draw += (_, e) =>
        {
            using (var b = new SolidBrush(Panel2)) e.Graphics.FillRectangle(b, e.Bounds);
            using (var pen = new Pen(Alpha(Acc2, 0.6))) e.Graphics.DrawRectangle(pen, 0, 0, e.Bounds.Width - 1, e.Bounds.Height - 1);
            var r = Rectangle.Inflate(e.Bounds, -S(10), -S(6));
            TextRenderer.DrawText(e.Graphics, e.ToolTipText, UiSmall, r, Ink, TextFormatFlags.WordBreak | TextFormatFlags.NoPrefix);
        };
        return tip;
    }

    // ── controles nativos (TextBox) e barra de titulo nas cores do tema ──
    [DllImport("uxtheme.dll", CharSet = CharSet.Unicode)]
    private static extern int SetWindowTheme(IntPtr hwnd, string? app, string? idList);

    public static void NativeBox(Control c)
    {
        c.BackColor = Panel;
        c.ForeColor = Ink;
        if (c is TextBoxBase tb) tb.BorderStyle = BorderStyle.None;
        void Apply() { try { SetWindowTheme(c.Handle, Current.Light ? "Explorer" : "DarkMode_Explorer", null); } catch (EntryPointNotFoundException) { } }
        if (c.IsHandleCreated) Apply();
        else c.HandleCreated += (_, _) => Apply();
    }

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);

    /// <summary>Barra de titulo com a cor do fundo, clara ou escura como o tema (Windows 10 20H1+ / 11).</summary>
    public static void TitleBar(Form f)
    {
        try
        {
            int dark = Current.Light ? 0 : 1;
            DwmSetWindowAttribute(f.Handle, 20, ref dark, sizeof(int));
            int color = Bg.R | (Bg.G << 8) | (Bg.B << 16);
            DwmSetWindowAttribute(f.Handle, 35, ref color, sizeof(int)); // DWMWA_CAPTION_COLOR (Windows 11)
        }
        catch (DllNotFoundException) { }
        catch (EntryPointNotFoundException) { }
    }

    /// <summary>Easing simples para entradas/saidas.</summary>
    public static double EaseOut(double t) => 1 - Math.Pow(1 - Math.Clamp(t, 0, 1), 3);
}
