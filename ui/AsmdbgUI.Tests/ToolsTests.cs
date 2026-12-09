using System.Reflection;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>P1: aba Ferramentas (estado, provedor, botao de download) com servidor falso e a escolha do
/// executavel depois do build.</summary>
internal static partial class Program
{
    private static JsonObject ToolsStatus(string provider, bool ready, string? clion) => (JsonObject)JsonNode.Parse($$"""
    {"provider": "{{provider}}", "ready": {{(ready ? "true" : "false")}},
     "missing": {{(ready ? "[]" : "[\"gcc\", \"gdb\"]")}}, "missing_packages": {{(ready ? "[]" : "[\"mingw\"]")}},
     "download_size": 276414382, "clion": {{(clion == null ? "null" : "\"" + clion.Replace("\\", "\\\\") + "\"")}},
     "toolchain_dir": "C:\\tc", "path_prefix": "C:\\tc\\mingw\\bin", "cmake": "C:\\tc\\cmake\\bin\\cmake.exe",
     "tools": [
       {"tool": "gcc", "path": {{(ready ? "\"C:\\\\tc\\\\gcc.exe\"" : "null")}}, "source": "{{provider}}", "package": "mingw", "version": "16.2.0-r3"},
       {"tool": "gdb", "path": {{(ready ? "\"C:\\\\tc\\\\gdb.exe\"" : "null")}}, "source": "{{provider}}", "package": "mingw", "version": "16.2.0-r3"},
       {"tool": "cmake", "path": "C:\\tc\\cmake.exe", "source": "asmdbg", "package": "cmake", "version": "4.5.1"},
       {"tool": "ninja", "path": "C:\\tc\\ninja.exe", "source": "asmdbg", "package": "ninja", "version": "1.13.2"},
       {"tool": "nasm", "path": "C:\\tc\\nasm.exe", "source": "asmdbg", "package": "nasm", "version": "3.02"}],
     "project": {"root": "C:\\p", "has_cmake": true, "build_dir": "C:\\p\\cmake-build-debug", "configured": false}
    }
    """)!;

    private static void Click(Control c) =>
        typeof(Control).GetMethod("OnClick", BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(c, [EventArgs.Empty]);

    private static void TestToolsPanelShowsMissing()
    {
        var p = new ToolsPanel(() => null) { Size = new Size(900, 500) };
        p.ApplyStatus(ToolsStatus("asmdbg", ready: false, clion: null));
        var rows = p.Grid.Rows;
        if (rows.Count != 5) throw new Exception("linhas: " + rows.Count);
        if (rows[0].Cells[3] != "falta" || rows[0].Cells[4] != "pacote mingw") throw new Exception("gcc: " + string.Join("|", rows[0].Cells));
        if (rows[4].Cells[3] != "ok" || rows[4].Cells[2] != "3.02") throw new Exception("nasm: " + string.Join("|", rows[4].Cells));
        if (!p.InstallButton.Visible || !p.InstallButton.Enabled) throw new Exception("botao de download devia aparecer");
        if (p.ClionButton.Enabled || !p.OwnButton.Active) throw new Exception("sem CLion: so o provedor do asmdbg");
        string text = p.Info.PlainText;
        if (!text.Contains("Faltam: mingw") || !text.Contains("263 MB") || !text.Contains("CLion não encontrado") || !text.Contains("o asmdbg configura"))
            throw new Exception("texto: " + text);
        p.Installing = true;
        p.SetProgress("[mingw] baixando 40%");
        if (p.InstallButton.Enabled || !p.Info.PlainText.Contains("[mingw] baixando 40%")) throw new Exception("progresso");
        p.Installing = false;
    }

    private static void TestToolsPanelProviderSwitch()
    {
        var calls = new List<(string, string)>();
        string provider = "asmdbg";
        ToolsPanel.CallFn fake = (cmd, args) =>
        {
            string a = args == null ? "" : System.Text.Json.JsonSerializer.Serialize(args);
            calls.Add((cmd, a));
            if (cmd == "tools_provider") provider = a.Contains("clion") ? "clion" : "asmdbg";
            return Task.FromResult<JsonNode?>(ToolsStatus(provider, ready: true, clion: @"C:\CLion 2026"));
        };
        var p = new ToolsPanel(() => fake) { Size = new Size(900, 500) };
        p.Reload(@"C:\p").GetAwaiter().GetResult();
        if (!p.ClionButton.Enabled || !p.OwnButton.Active || p.InstallButton.Visible) throw new Exception("estado inicial");
        Click(p.ClionButton);
        if (calls.Last() != ("tools_provider", "{\"provider\":\"clion\"}")) throw new Exception("chamada: " + calls.Last());
        if (!p.ClionButton.Active || p.OwnButton.Active) throw new Exception("CLion devia ficar ativo");
        if (!p.Info.PlainText.Contains("ferramentas do CLion")) throw new Exception("texto: " + p.Info.PlainText);
        Click(p.OwnButton);
        if (!p.OwnButton.Active) throw new Exception("volta para o asmdbg");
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
