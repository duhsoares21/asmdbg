using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>CM1: valores dos XMM no mapa de registradores e a janela "Sobre o asmdbg".</summary>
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
        foreach (var bad in new[] { null, "", "12", new string('g', 32) })
            if (VectorValue.Parse(bad) != null) throw new Exception("aceitou " + bad);
    }

    private static void TestRegisterMapShowsVectorValues()
    {
        var values = new Dictionary<string, VectorValue> { ["xmm9"] = VectorValue.Parse(SampleHex)! };
        using var form = new RegisterMapForm(new Dictionary<string, long>(), values);
        form.Map.Select("XMM9");
        Has("Valor agora: 0x" + SampleHex, form.Detail.PlainText);
        Has("[0] 1.5  [1] -2", form.Detail.PlainText);
        form.Map.Select("ZMM9");
        Has("Bits 127–0 agora (XMM9): 0x" + SampleHex, form.Detail.PlainText);
        form.Map.Select("XMM20");
        Has("XMM0 a XMM15", form.Detail.PlainText);
        form.Map.Select("XMM9");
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
