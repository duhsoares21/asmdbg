using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>CM1 e CM8b: valores vetoriais no mapa de registradores e a janela "Sobre o asmdbg".</summary>
internal static partial class Program
{
    // floats 1.5, -2, 0.1, 1e10 (elemento 0 primeiro)
    private const string SampleHex = "501502F93DCCCCCDC00000003FC00000";

    private static void Has(string part, string text)
    {
        if (!text.Contains(part, StringComparison.Ordinal)) throw new Exception($"faltou {Show(part)} em {Show(text)}");
    }

    private static void TestVectorValueReadings()
    {
        var v = VectorValue.Parse(SampleHex)!;
        Eq("0x" + SampleHex, v.Hex, "hex");
        var r = v.Readings().ToDictionary(x => x.Type, x => string.Join(" ", x.Elements));
        Eq("1.5 -2 0.1 1E+10", r["float"], "float");
        Eq("1069547520 -1073741824 1036831949 1343554297", r["int32"], "int32");
        Eq("0 0 -64 63 0 0 0 -64 -51 -52 -52 61 -7 2 21 80", r["int8"], "int8");
        Eq("1.5 -2.25", string.Join(" ", VectorValue.Parse("C0020000000000003FF8000000000000")!.Readings()[1].Elements), "double");
        foreach (var bad in new[] { null, "", "12", new string('g', 32), new string('0', 48) })
            if (VectorValue.Parse(bad) != null) throw new Exception("aceitou " + bad);
        var wide = VectorValue.Parse("C0020000000000003FF8000000000000" + SampleHex)!;
        Eq("256 0x" + SampleHex, $"{wide.Bits} {wide.Low(128).Hex}", "metade baixa");
        Eq("1.5 -2.25", string.Join(" ", wide.Readings()[1].Elements[2..]), "double da metade alta");
        Eq("4 8 32", $"{wide.Doubles.Length} {wide.Int32s.Length} {wide.Int8s.Length}", "quantidade de elementos");
    }

    private static JsonObject Register(string name, string hex) => new() { ["name"] = name, ["hex"] = hex };

    /// <summary>O estado que o servidor manda, com o registrador 9 (e o 20 e o K1, com AVX-512).</summary>
    private static VectorRegisters Vectors(bool avx = true, bool avx512 = false)
    {
        string high = new('A', 32);
        var wide = new JsonArray();
        var masks = new JsonArray();
        if (avx512)
        {
            wide.Add(Register("zmm9", new string('B', 64) + high + SampleHex));
            wide.Add(Register("zmm20", new string('C', 96) + SampleHex));
            masks.Add(Register("k1", "00000000000000f5"));
        }
        else if (avx) wide.Add(Register("ymm9", high + SampleHex));
        return VectorRegisters.FromState(new JsonObject
        {
            ["vectors"] = new JsonArray(Register("xmm9", SampleHex)),
            ["avx"] = avx, ["avx512"] = avx512, ["wide_vectors"] = wide, ["masks"] = masks,
        });
    }

    private static string DetailOf(RegisterMapForm form, string name)
    {
        form.Map.Select(name);
        return form.Detail.PlainText;
    }

    private static void TestRegisterMapShowsYmmAndWhatTheCpuLacks()
    {
        string high = new('A', 32);
        using var form = new RegisterMapForm(new Dictionary<string, long>(), Vectors());
        Has("Valor agora: 0x" + high + SampleHex, DetailOf(form, "YMM9"));
        Has("[7] -", form.Detail.PlainText);
        Has("Valor agora: 0x" + SampleHex, DetailOf(form, "XMM9"));
        Has("ZMM9: não disponível nesta CPU (precisa de AVX-512)", DetailOf(form, "ZMM9"));
        Has("Bits 255–0 agora (YMM9): 0x" + high + SampleHex, form.Detail.PlainText);
        foreach (var name in new[] { "XMM20", "YMM20", "ZMM20", "K1" })
            Has(name + ": não disponível nesta CPU (precisa de AVX-512)", DetailOf(form, name));
        Has("não informou o YMM3", DetailOf(form, "YMM3"));
        form.SetValues(new Dictionary<string, long>(), Vectors(avx: false));
        Has("YMM9: não disponível nesta CPU (precisa de AVX)", DetailOf(form, "YMM9"));
        Has("Bits 127–0 agora (XMM9): 0x" + SampleHex, form.Detail.PlainText);
        form.SetValues(null);
        Has("quando o programa estiver parado", DetailOf(form, "K1"));
    }

    private static void TestRegisterMapShowsAvx512Values()
    {
        using var form = new RegisterMapForm(new Dictionary<string, long>(), Vectors(avx512: true));
        Has("Valor agora: 0x" + new string('B', 64) + new string('A', 32) + SampleHex, DetailOf(form, "ZMM9"));
        Has("Valor agora: 0x" + new string('A', 32) + SampleHex, DetailOf(form, "YMM9"));
        Has("Valor agora: 0x" + SampleHex, DetailOf(form, "XMM20"));
        Has("Valor agora: 0x00000000000000F5 = 245", DetailOf(form, "K1"));
    }

    private static void TestRegisterMapShowsVectorValues()
    {
        using var form = new RegisterMapForm(new Dictionary<string, long>(), Vectors());
        form.Map.Select("XMM9");
        Has("Valor agora: 0x" + SampleHex, form.Detail.PlainText);
        Has("[0] 1.5  [1] -2", form.Detail.PlainText);
        form.Map.Select("ZMM9");
        form.SetValues(null);
        Has("quando o programa estiver parado", form.Detail.PlainText);
        // um bloco so: um registrador vetorial de cada vez
        Eq("ZMM9", string.Join(",", form.Map.Spots.Where(s => s.Key.StartsWith("ZMM") && s.Key != "ZMM0").Select(s => s.Key)), "barras ZMM");
        Eq("@V-,@V+", string.Join(",", form.Map.Spots.Where(s => s.Key.StartsWith('@')).Select(s => s.Key)), "setas");
    }

    private static void TestAboutShowsVersionsToolsAndLicenses()
    {
        using var dlg = new AboutDialog("1.2.3", "1.2.4", ToolsStatus(ready: false));
        Has("Interface: 1.2.3", dlg.PlainText);
        Has("Núcleo (asmdbg.exe): 1.2.4", dlg.PlainText);
        Has("mingw 16.2.0-r3 (gcc, gdb): não baixado", dlg.PlainText);
        Has("nasm 3.02" + Environment.NewLine, dlg.PlainText);
        Has("SIL Open Font License", dlg.PlainText);
        using var offline = new AboutDialog("1.2.3", null, null);
        Has("sem resposta", offline.PlainText);
        if (AboutDialog.LicenseFolder(AppContext.BaseDirectory) is not { } folder || !File.Exists(Path.Combine(folder, "LICENSE.md")))
            throw new Exception("LICENSE.md nao encontrado");
    }
}
