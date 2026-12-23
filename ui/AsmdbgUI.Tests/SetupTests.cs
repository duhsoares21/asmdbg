using AsmdbgSetup;
using Microsoft.Win32;

namespace AsmdbgUI.Tests;

/// <summary>FX4c: a associacao do .tflow que o instalador grava (Installer.RegisterTflow). Nunca na raiz real:
/// numa chave de teste do HKCU. Com ASMDBG_TEST_CLASSES e ASMDBG_TEST_INSTALL (tests/test_core_uninstall.py) grava
/// ali e deixa as chaves para o desinstalador apagar; sem elas usa uma chave propria e apaga no fim.</summary>
internal static partial class Program
{
    private static void TestSetupTflowAssociation()
    {
        string? given = Environment.GetEnvironmentVariable("ASMDBG_TEST_CLASSES");
        string root = $@"Software\asmdbg-test-{Environment.ProcessId}";
        string classes = given ?? $@"{root}\Classes";
        string dir = Environment.GetEnvironmentVariable("ASMDBG_TEST_INSTALL") ?? Path.Combine(Path.GetTempPath(), "asmdbg com espaço");
        if (classes.Equals(Installer.ClassesKey, StringComparison.OrdinalIgnoreCase)) throw new Exception("teste na raiz real");
        try
        {
            Installer.RegisterTflow(dir, classes);
            string Read(string key, string name = "") =>
                Registry.CurrentUser.OpenSubKey($@"{classes}\{key}")?.GetValue(name) as string ?? "(nada)";
            Eq("asmdbg.tflow", Read(".tflow"), "extensao -> ProgId");
            Eq("", Read(@".tflow\OpenWithProgids", "asmdbg.tflow"), "Abrir com");
            Eq("Gravação do TimeFlow", Read("asmdbg.tflow"), "nome do tipo");
            Eq($"\"{Path.Combine(dir, "TimeFlow.exe")}\" \"%1\"", Read(@"asmdbg.tflow\shell\open\command"), "comando de abrir");
            Eq($"\"{Path.Combine(dir, "AsmdbgUI.exe")}\",0", Read(@"asmdbg.tflow\DefaultIcon"), "icone");
        }
        finally
        {
            if (given == null) Registry.CurrentUser.DeleteSubKeyTree(root, throwOnMissingSubKey: false);
        }
    }
}
