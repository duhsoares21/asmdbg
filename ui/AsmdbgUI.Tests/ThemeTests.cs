using System.Drawing.Imaging;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Temas (Palette), a preferencia gravada e a tela de Configuracoes.</summary>
internal static partial class Program
{
    private static string SettingsFile => Environment.GetEnvironmentVariable("ASMDBG_UI_SETTINGS")!;

    /// <summary>Roda `body` com o tema em uso e devolve o que estava antes.</summary>
    private static void InTheme(Palette palette, Action body)
    {
        var before = Theme.Current;
        Theme.Use(palette);
        try { body(); }
        finally { Theme.Use(before); }
    }

    private static double Contrast(Color a, Color b)
    {
        static double Channel(int v) { double c = v / 255.0; return c <= 0.03928 ? c / 12.92 : Math.Pow((c + 0.055) / 1.055, 2.4); }
        static double Luminance(Color c) => 0.2126 * Channel(c.R) + 0.7152 * Channel(c.G) + 0.0722 * Channel(c.B);
        double x = Luminance(a), y = Luminance(b);
        return (Math.Max(x, y) + 0.05) / (Math.Min(x, y) + 0.05);
    }

    private static Color Blend(Color back, Color over, double alpha) => Theme.Mix(back, Color.FromArgb(255, over), (float)alpha);

    private static void TestThemeContrast()
    {
        // o Synthwave fica como sempre foi (o Dim dele tem menos contraste, decisao do usuario)
        foreach (var p in new[] { Palette.LightTheme, Palette.DarkTheme })
        {
            Color[] backs = [p.Bg, p.Panel, p.Panel2, Blend(p.Panel, p.Cur, p.Cur.A / 255.0), Blend(p.Panel, p.Sel, p.Sel.A / 255.0)];
            Color[] widths = [p.Width128, p.Width64, p.Width32, p.Width16, p.Width8];
            Color[] texts = [p.Ink, p.Mut, p.Dim, p.Acc, p.Acc2, p.Ok, p.Warn, p.Err, p.Num, p.Lab, p.Str, p.BarIcon, .. widths];
            foreach (var text in texts)
                foreach (var back in backs)
                    if (Contrast(text, back) < 4.5) throw new Exception($"{p.Id}: {text} sobre {back} = {Contrast(text, back):0.00}");
            // item selecionado: menu, bits e pilulas do mapa de registradores
            foreach (var back in widths.Select(c => Blend(p.Panel, c, 0.55)).Append(p.MenuHover).Append(Blend(p.Panel, p.Ok, 0.35)))
                if (Contrast(p.Strong, back) < 4.5) throw new Exception($"{p.Id}: selecionado sobre {back} = {Contrast(p.Strong, back):0.00}");
        }
    }

    private static void TestDataFolderInsideAndOutsideAPackage()
    {
        string outside = AppFolder.In(@"C:\U\Local", null), inside = AppFolder.In(@"C:\U\Local", "asmdbg.IDE_05n");
        if (outside != @"C:\U\Local\asmdbg") throw new Exception(outside);
        if (inside != @"C:\U\Local\Packages\asmdbg.IDE_05n\LocalCache\Local\asmdbg") throw new Exception(inside);
    }

    private static void TestThemeChoiceIsSavedForNextStart()
    {
        var running = Theme.Current;
        var before = Theme.Chosen;
        try
        {
            Theme.Chosen = Palette.LightTheme;
            if (Theme.Current != running) throw new Exception("a escolha trocou o tema em uso");
            string saved = JsonNode.Parse(File.ReadAllText(SettingsFile))!["ThemeName"]!.GetValue<string>();
            if (saved != "light") throw new Exception("gravado: " + saved);

            // outra janela do asmdbg troca o tema; esta grava outra preferencia e nao pode desfazer a troca
            var other = JsonNode.Parse(File.ReadAllText(SettingsFile))!;
            other["ThemeName"] = "dark";
            File.WriteAllText(SettingsFile, other.ToJsonString());
            Theme.DosSpeed = Theme.DosSpeed;
            saved = JsonNode.Parse(File.ReadAllText(SettingsFile))!["ThemeName"]!.GetValue<string>();
            if (saved != "dark") throw new Exception("a troca feita pela outra janela se perdeu: " + saved);
        }
        finally { Theme.Chosen = before; }
        if (Palette.Find("nao-existe") != Palette.Synthwave || Palette.Find(null) != Palette.Synthwave)
            throw new Exception("tema desconhecido deveria cair no padrao");
    }

    private static void TestDecorationIsOnlyInSynthwave()
    {
        bool before = Theme.Decoration;
        try
        {
            Theme.Decoration = true;
            foreach (var p in Palette.All)
                InTheme(p, () => { if (Theme.Decoration != (p == Palette.Synthwave)) throw new Exception(p.Id + ": decoracao = " + Theme.Decoration); });
            if (!Theme.Decoration) throw new Exception("passar por outro tema apagou a preferencia de decoracao");
        }
        finally { Theme.Decoration = before; }
    }

    private static void TestSettingsDialogChoosesTheme()
    {
        var before = Theme.Chosen;
        try
        {
            Theme.Chosen = Theme.Current;
            using var dlg = new SettingsDialog();
            if (dlg.Cards.Count(c => c.Chosen) != 1 || !dlg.Cards.Single(c => c.Chosen).Palette.Equals(Theme.Current)) throw new Exception("cartao marcado errado");
            if (dlg.ThemeNote.Contains("fechar e abrir", StringComparison.Ordinal)) throw new Exception("avisou sem ter troca");
            var dark = dlg.Cards.Single(c => c.Palette == Palette.DarkTheme);
            KeyDown.Invoke(dark, [new KeyEventArgs(Keys.Space)]);
            if (Theme.Chosen != Palette.DarkTheme || !dark.Chosen) throw new Exception("a escolha nao foi gravada");
            if (!dlg.ThemeNote.Contains("Dark entra quando você fechar e abrir", StringComparison.Ordinal)) throw new Exception("sem aviso: " + dlg.ThemeNote);
            KeyDown.Invoke(dlg.Cards.Single(c => c.Palette == Theme.Current), [new KeyEventArgs(Keys.Enter)]);
            if (dlg.ThemeNote.Contains("fechar e abrir", StringComparison.Ordinal)) throw new Exception("aviso ficou depois de voltar ao tema em uso");
        }
        finally { Theme.Chosen = before; }
        InTheme(Palette.LightTheme, () =>
        {
            using var light = new SettingsDialog();
            if (light.DecorationButton.Enabled) throw new Exception("decoracao habilitada no Light");
        });
    }

    private static void TestThemesPaintWithoutNeonColors()
    {
        // barra e mapa de registradores pintados no Light: nenhum pixel com uma cor do Synthwave
        var s = Palette.Synthwave;
        var neonColors = new[] { s.Bg, s.Panel, s.Panel2, s.Ink, s.Mut, s.Line, s.Acc, s.Acc2, s.Ok, s.Warn, s.Num, s.Width128, s.Width64, s.Width16 }
            .Select(c => c.ToArgb()).ToHashSet();
        InTheme(Palette.LightTheme, () =>
        {
            using var bar = new TopBar { Size = new Size(900, 63), BackColor = Theme.Bg };
            using var map = new RegisterMapView { Size = new Size(1500, 1000) };
            foreach (Control c in new Control[] { bar, map })
            {
                c.CreateControl();
                using var bmp = new Bitmap(c.Width, c.Height, PixelFormat.Format32bppArgb);
                c.DrawToBitmap(bmp, new Rectangle(Point.Empty, c.Size));
                int neon = 0, painted = 0;
                for (int y = 0; y < bmp.Height; y++)
                    for (int x = 0; x < bmp.Width; x++)
                    {
                        var px = bmp.GetPixel(x, y);
                        if (px.ToArgb() != Theme.Bg.ToArgb() && px.ToArgb() != Theme.Panel.ToArgb()) painted++;
                        if (neonColors.Contains(px.ToArgb())) neon++;
                    }
                if (painted < 50) throw new Exception(c.GetType().Name + ": nada pintado");
                if (neon > 0) throw new Exception($"{c.GetType().Name}: {neon} pixels de neon no Light");
            }
        });
    }
}
