using System.Reflection;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>P1: aba Ferramentas (estado e botao de download) com servidor falso e a escolha do
/// executavel depois do build.</summary>
internal static partial class Program
{
    private static JsonObject ToolsStatus(bool ready) => (JsonObject)JsonNode.Parse($$"""
    {"ready": {{(ready ? "true" : "false")}},
     "missing": {{(ready ? "[]" : "[\"gcc\", \"gdb\"]")}}, "missing_packages": {{(ready ? "[]" : "[\"mingw\"]")}},
     "download_size": 276414382,
     "toolchain_dir": "C:\\tc", "path_prefix": "C:\\tc\\mingw\\bin", "cmake": "C:\\tc\\cmake\\bin\\cmake.exe",
     "tools": [
       {"tool": "gcc", "path": {{(ready ? "\"C:\\\\tc\\\\gcc.exe\"" : "null")}}, "package": "mingw", "version": "16.2.0-r3"},
       {"tool": "gdb", "path": {{(ready ? "\"C:\\\\tc\\\\gdb.exe\"" : "null")}}, "package": "mingw", "version": "16.2.0-r3"},
       {"tool": "cmake", "path": "C:\\tc\\cmake.exe", "package": "cmake", "version": "4.5.1"},
       {"tool": "ninja", "path": "C:\\tc\\ninja.exe", "package": "ninja", "version": "1.13.2"},
       {"tool": "nasm", "path": "C:\\tc\\nasm.exe", "package": "nasm", "version": "3.02"}],
     "project": {"root": "C:\\p", "has_cmake": true, "build_dir": "C:\\p\\cmake-build-debug", "configured": false}
    }
    """)!;

    private static void Click(Control c) =>
        typeof(Control).GetMethod("OnClick", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(c, [EventArgs.Empty]);

    private static void TestToolsPanelShowsMissing()
    {
        var p = new ToolsPanel(() => null) { Size = new Size(900, 500) };
        p.ApplyStatus(ToolsStatus(ready: false));
        var rows = p.Grid.Rows;
        if (rows.Count != 5) throw new Exception("linhas: " + rows.Count);
        if (rows[0].Cells[2] != "falta" || rows[0].Cells[3] != "pacote mingw") throw new Exception("gcc: " + string.Join("|", rows[0].Cells));
        if (rows[4].Cells[2] != "ok" || rows[4].Cells[1] != "3.02") throw new Exception("nasm: " + string.Join("|", rows[4].Cells));
        if (!p.InstallButton.Visible || !p.InstallButton.Enabled) throw new Exception("botao de download devia aparecer");
        string text = p.Info.PlainText;
        if (!text.Contains("Faltam: mingw") || !text.Contains("263 MB") || text.Contains("CLion") || !text.Contains("o asmdbg configura"))
            throw new Exception("texto: " + text);
        p.Installing = true;
        p.SetProgress("[mingw] baixando 40%");
        if (p.InstallButton.Enabled || !p.Info.PlainText.Contains("[mingw] baixando 40%")) throw new Exception("progresso");
        p.Installing = false;
    }

    private static void TestToolsPanelReloadReady()
    {
        var calls = new List<(string, string)>();
        ToolsPanel.CallFn fake = (cmd, args) =>
        {
            calls.Add((cmd, args == null ? "" : System.Text.Json.JsonSerializer.Serialize(args)));
            return Task.FromResult<JsonNode?>(ToolsStatus(ready: true));
        };
        var p = new ToolsPanel(() => fake) { Size = new Size(900, 500) };
        p.Reload(@"C:\p").GetAwaiter().GetResult();
        if (calls.Single().Item1 != "tools_status" || p.InstallButton.Visible) throw new Exception("estado: " + string.Join(",", calls));
        if (!p.Info.PlainText.Contains("ferramentas do asmdbg")) throw new Exception("texto: " + p.Info.PlainText);
        // sem escolha de provedor: so o atualizar e o baixar na barra
        if (p.Controls.OfType<NeonButton>().Count() != 2 || ToolsPanel.Title.Contains("CLion")) throw new Exception("barra com botoes a mais");
    }

    private static void TestPickBuiltExe()
    {
        string dir = Path.Combine(Path.GetTempPath(), $"asmdbg-pick-{Environment.ProcessId}");
        Directory.CreateDirectory(dir);
        try
        {
            string a = Path.Combine(dir, "game.exe"), b = Path.Combine(dir, "other.exe");
            File.WriteAllText(a, "");
            File.WriteAllText(b, "");
            File.SetLastWriteTimeUtc(a, DateTime.UtcNow.AddMinutes(-5));
            if (MainForm.PickBuiltExe(dir, @"C:\old\build\game.exe") != a) throw new Exception("mesmo nome");
            if (MainForm.PickBuiltExe(dir, null) != b) throw new Exception("mais novo");
            if (MainForm.PickBuiltExe(Path.Combine(dir, "nao"), null) != null) throw new Exception("pasta inexistente");
        }
        finally { Directory.Delete(dir, true); }
    }
}
