namespace AsmdbgUI;

/// <summary>Cores das celulas do terminal no tema em uso.</summary>
internal static class TerminalColors
{
    private const double MinimumContrast = 4.5;
    private static readonly Dictionary<(int Text, int Back), Color> ReadableCache = [];

    /// <summary>Cor pedida pelo programa: 0-15 do tema, 16-231 cubo 6x6x6, 232-255 cinzas, ou RGB.</summary>
    public static Color Of(TerminalColor color, Color standard)
    {
        if (color.IsDefault) return standard;
        if (color.IsRgb) return color.Rgb;
        int i = color.Index;
        if (i < 16) return Theme.Current.Ansi[i];
        if (i >= 232) { int gray = 8 + (i - 232) * 10; return Color.FromArgb(255, gray, gray, gray); }
        static int Level(int v) => v == 0 ? 0 : 55 + v * 40;
        i -= 16;
        return Color.FromArgb(255, Level(i / 36), Level(i / 6 % 6), Level(i % 6));
    }

    /// <summary>A cor do texto, clareada ou escurecida ate dar para ler sobre o fundo: os programas escolhem as cores
    /// pensando em fundo escuro, e no tema Light um texto branco sumiria.</summary>
    public static Color Readable(Color text, Color back)
    {
        var key = (text.ToArgb(), back.ToArgb());
        if (ReadableCache.TryGetValue(key, out var known)) return known;
        var goal = Contrast(Color.White, back) >= Contrast(Color.Black, back) ? Color.White : Color.Black;
        var result = text;
        for (int step = 1; step <= 20 && Contrast(result, back) < MinimumContrast; step++) result = Theme.Mix(text, goal, step / 20f);
        if (ReadableCache.Count > 4096) ReadableCache.Clear();
        return ReadableCache[key] = result;
    }

    /// <summary>Contraste da WCAG, de 1 a 21.</summary>
    public static double Contrast(Color a, Color b)
    {
        double x = Luminance(a), y = Luminance(b);
        return (Math.Max(x, y) + 0.05) / (Math.Min(x, y) + 0.05);
    }

    private static double Luminance(Color c)
    {
        static double Channel(int v) { double x = v / 255.0; return x <= 0.03928 ? x / 12.92 : Math.Pow((x + 0.055) / 1.055, 2.4); }
        return 0.2126 * Channel(c.R) + 0.7152 * Channel(c.G) + 0.0722 * Channel(c.B);
    }
}
