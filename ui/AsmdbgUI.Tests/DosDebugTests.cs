using System.Reflection;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>X4: aba DOS (historico, watchpoints, breakpoints de INT) e os botoes de voltar no tempo.</summary>
internal static partial class Program
{
    private static void TestDosIntBreakParse()
    {
        foreach (var (txt, n, ah) in new (string, int, int?)[]
                 { ("21h", 0x21, null), ("0x21", 0x21, null), ("21", 0x21, null), ("INT 10h", 0x10, null), ("21h 09h", 0x21, 9),
                   ("21h,AH=09h", 0x21, 9), ("21/9", 0x21, 9), ("16h ah=0", 0x16, 0) })
        {
            var p = MainForm.ParseIntBreak(txt);
            if (p == null || p.Value.Int != n || p.Value.Ah != ah) throw new Exception($"{txt}: {p}");
        }
        foreach (var bad in new[] { "", "zz", "123h", "21h 09h 3" })
            if (MainForm.ParseIntBreak(bad) != null) throw new Exception("aceitou " + bad);
    }

    private static void TestDosDebugTab()
    {
        // um arquivo so deste teste; depois volta o do Program.Main (nunca null: os testes seguintes gravariam no
        // ui-settings.json real do usuario — era como as opcoes do Gravar de TimeFlowX64Options iam parar la)
        string? previous = Environment.GetEnvironmentVariable("ASMDBG_UI_SETTINGS");
        string settings = Path.Combine(Path.GetTempPath(), $"asmdbg-ui-test-dos-{Environment.ProcessId}.json");
        Environment.SetEnvironmentVariable("ASMDBG_UI_SETTINGS", settings);
        try
        {
            using var form = new MainForm([]);
            var items = (NeonGrid)typeof(MainForm).GetField("_dosItems", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(form)!;
            var hist = (NeonGrid)typeof(MainForm).GetField("_dosHist", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(form)!;
            form.ShowDosItems(new JsonObject
            {
                ["int_breaks"] = new JsonArray(new JsonObject { ["id"] = "4", ["int"] = 0x21, ["ah"] = 9 }, new JsonObject { ["id"] = "5", ["int"] = 0x10, ["ah"] = null }),
                ["watches"] = new JsonArray(new JsonObject { ["id"] = "6", ["expr"] = "total", ["kind"] = "read", ["where"] = "0800:0144, 2 bytes" }),
            });
            string got = string.Join(" | ", items.Rows.Select(r => string.Join(";", r.Cells)));
            if (got != "INT;INT 21h com AH=09h;antes do INT | INT;INT 10h;antes do INT | watch · leitura;total;0800:0144, 2 bytes")
                throw new Exception("lista: " + got);
            if (items.Rows[0].Tag is not ("int", "4") || items.Rows[2].Tag is not ("watch", "6")) throw new Exception("tags");
            var arr = new JsonArray();
            for (int i = 0; i < 3; i++)
                arr.Add(new JsonObject { ["seg_off"] = $"0800:01{i:X2}", ["text"] = "add ax, cx", ["src"] = $"main.asm:{10 + i}", ["file"] = @"C:\p\main.asm", ["line"] = 10 + i });
            form.ShowDosHistory(new JsonObject { ["items"] = arr, ["size"] = 1234, ["capacity"] = 50000 });
            if (hist.Rows.Count != 3 || !hist.Rows[2].Current || hist.Rows[0].Current || hist.Rows[2].Cells[0] != "◂") throw new Exception("historico");
            if (hist.Rows[1].Tag is not (@"C:\p\main.asm", 11)) throw new Exception("tag do historico");
            var title = (Label)typeof(MainForm).GetField("_dosHistTitle", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(form)!;
            if (!title.Text.Contains("1.234 de 50.000")) throw new Exception("titulo: " + title.Text);
            form.ShowDosHistory(new JsonObject { ["items"] = new JsonArray(), ["size"] = 0, ["capacity"] = 0 });
            if (hist.Rows.Count != 0 || !title.Text.Contains("aparece quando")) throw new Exception("historico vazio: " + title.Text);
            // sem projeto DOS os botoes de voltar ficam desabilitados
            typeof(MainForm).GetMethod("UpdateButtons", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(form, null);
            foreach (var name in new[] { "_btnBack", "_btnBackCont" })
            {
                var b = (BarButton)typeof(MainForm).GetField(name, BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(form)!;
                if (b.Enabled) throw new Exception(name + " habilitado sem programa DOS");
            }
        }
        finally
        {
            Environment.SetEnvironmentVariable("ASMDBG_UI_SETTINGS", previous);
            if (File.Exists(settings)) File.Delete(settings);
        }
    }
}
