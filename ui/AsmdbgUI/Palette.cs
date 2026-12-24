namespace AsmdbgUI;

/// <summary>Cores de um tema, com os nomes do mockup (docs/design/asmdbg Barra e Temas.html).</summary>
internal sealed class Palette
{
    /// <summary>Nome gravado nas preferencias.</summary>
    public required string Id { get; init; }
    public required string Title { get; init; }
    public required string Description { get; init; }
    /// <summary>Synthwave: brilhos, gradientes de fundo e a decoracao (sol, grade, horizonte).</summary>
    public bool Neon { get; init; }
    /// <summary>Fundo claro: barra de titulo e barras de rolagem claras do Windows.</summary>
    public bool Light { get; init; }

    public required Color Bg { get; init; }
    public required Color Panel { get; init; }
    public required Color Panel2 { get; init; }
    public required Color Ink { get; init; }
    public required Color Mut { get; init; }
    public required Color Dim { get; init; }
    public required Color Line { get; init; }
    public required Color Acc { get; init; }
    public required Color Acc2 { get; init; }
    public required Color Ok { get; init; }
    public required Color Warn { get; init; }
    public required Color Err { get; init; }
    public required Color Num { get; init; }
    public required Color Lab { get; init; }
    public required Color Str { get; init; }
    /// <summary>Icones da barra de acoes.</summary>
    public required Color BarIcon { get; init; }
    /// <summary>Texto e contorno do item selecionado, sobre um fundo colorido.</summary>
    public required Color Strong { get; init; }
    /// <summary>Preenchimento do ponto atual no fluxo do TimeFlow.</summary>
    public required Color Mark { get; init; }
    /// <summary>Fundo translucido de blocos sobre o painel (registradores, pilha).</summary>
    public required Color Tint { get; init; }
    /// <summary>Linha atual e item escolhido (Acc translucido).</summary>
    public required Color Cur { get; init; }
    /// <summary>Selecao e item sob o mouse (Acc2 translucido).</summary>
    public required Color Sel { get; init; }
    public required Color MenuHover { get; init; }
    // larguras do mapa de registradores
    public required Color Width128 { get; init; }
    public required Color Width64 { get; init; }
    public required Color Width32 { get; init; }
    public required Color Width16 { get; init; }
    public required Color Width8 { get; init; }

    private Color[]? _ansi;

    /// <summary>As 16 cores ANSI do terminal: preto, vermelho, verde, amarelo, azul, magenta, ciano e branco, depois as
    /// versoes claras. O texto ainda passa pelo contraste minimo do TerminalColors.</summary>
    public Color[] Ansi => _ansi ??=
    [
        Light ? Ink : Bg, Err, Ok, Warn, Width64, Acc, Acc2, Light ? Line : Mut,
        Dim, Vivid(Err), Vivid(Ok), Num, Vivid(Width64), Vivid(Acc), Vivid(Acc2), Rgb(0xffffff),
    ];

    private Color Vivid(Color c) => Theme.Mix(c, Strong, 0.25f);

    private static Color Rgb(int v) => Color.FromArgb(255, (v >> 16) & 255, (v >> 8) & 255, v & 255);
    private static Color Over(int v, int alpha) => Color.FromArgb(alpha, Rgb(v));

    public static readonly Palette Synthwave = new()
    {
        Id = "synthwave", Title = "Synthwave", Description = "Neon escuro (padrão)", Neon = true,
        Bg = Rgb(0x0b0418), Panel = Rgb(0x120726), Panel2 = Rgb(0x170a31),
        Ink = Rgb(0xf2e9ff), Mut = Rgb(0xb9a9dc), Dim = Rgb(0x8571b0), Line = Rgb(0x2d1655),
        Acc = Rgb(0xff3ea5), Acc2 = Rgb(0x22e4ff),
        Ok = Rgb(0x3dffb0), Warn = Rgb(0xffb347), Err = Rgb(0xff4d6d),
        Num = Rgb(0xffd166), Lab = Rgb(0xc792ff), Str = Rgb(0x7ee8c7),
        BarIcon = Rgb(0x22e4ff), Strong = Rgb(0xffffff), Mark = Rgb(0xffe3f3),
        Tint = Over(0xffffff, 4), Cur = Over(0xff3ea5, 41), Sel = Over(0x22e4ff, 36),
        MenuHover = Rgb(0x6f1d5d),
        Width128 = Rgb(0x3ddfc8), Width64 = Rgb(0x4d8dff), Width32 = Rgb(0x3dffb0), Width16 = Rgb(0xb07bff), Width8 = Rgb(0xffa04d),
    };

    public static readonly Palette LightTheme = new()
    {
        Id = "light", Title = "Light", Description = "Claro, sem efeitos", Light = true,
        Bg = Rgb(0xe9ebef), Panel = Rgb(0xffffff), Panel2 = Rgb(0xf3f4f7),
        Ink = Rgb(0x1b1f27), Mut = Rgb(0x4a5262), Dim = Rgb(0x5f6776), Line = Rgb(0xcdd2db),
        Acc = Rgb(0xb3246b), Acc2 = Rgb(0x0a6785),
        Ok = Rgb(0x1a7340), Warn = Rgb(0x8a5400), Err = Rgb(0xbd2530),
        Num = Rgb(0x85560a), Lab = Rgb(0x6b3fb0), Str = Rgb(0x1f6f5c),
        BarIcon = Rgb(0x3b4454), Strong = Rgb(0x1b1f27), Mark = Rgb(0x1b1f27),
        Tint = Over(0x000000, 5), Cur = Over(0xb3246b, 26), Sel = Over(0x0a6785, 31),
        MenuHover = Rgb(0xe5c6d8),
        Width128 = Rgb(0x1f6f5c), Width64 = Rgb(0x2458b8), Width32 = Rgb(0x1a7340), Width16 = Rgb(0x6b3fb0), Width8 = Rgb(0x9c4a08),
    };

    public static readonly Palette DarkTheme = new()
    {
        Id = "dark", Title = "Dark", Description = "Cinza escuro, sem efeitos",
        Bg = Rgb(0x15171b), Panel = Rgb(0x1c1f24), Panel2 = Rgb(0x252930),
        Ink = Rgb(0xe4e7ec), Mut = Rgb(0xb0b7c3), Dim = Rgb(0x969faf), Line = Rgb(0x363c47),
        Acc = Rgb(0xec7fae), Acc2 = Rgb(0x62b8dc),
        Ok = Rgb(0x5fc78f), Warn = Rgb(0xe0a94f), Err = Rgb(0xf2777a),
        Num = Rgb(0xdcbf7a), Lab = Rgb(0xb9a0ea), Str = Rgb(0x8cc9a5),
        BarIcon = Rgb(0xc5cbd6), Strong = Rgb(0xffffff), Mark = Rgb(0xe4e7ec),
        Tint = Over(0xffffff, 5), Cur = Over(0xec7fae, 41), Sel = Over(0x62b8dc, 36),
        MenuHover = Rgb(0x513c4c),
        Width128 = Rgb(0x8cc9a5), Width64 = Rgb(0x7aa7f0), Width32 = Rgb(0x5fc78f), Width16 = Rgb(0xb9a0ea), Width8 = Rgb(0xe39a62),
    };

    /// <summary>Na ordem da tela de Configuracoes; o primeiro e o padrao.</summary>
    public static readonly IReadOnlyList<Palette> All = [Synthwave, LightTheme, DarkTheme];

    /// <summary>O tema com esse nome, ou o padrao se o nome nao existe.</summary>
    public static Palette Find(string? id) => All.FirstOrDefault(p => p.Id == id) ?? Synthwave;
}
