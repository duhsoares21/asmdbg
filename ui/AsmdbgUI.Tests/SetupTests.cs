using AsmdbgSetup;
using Microsoft.Win32;

namespace AsmdbgUI.Tests;

/// <summary>FX4c: a associacao do .tflow que o instalador grava (Installer.RegisterTflow). Nunca na raiz real:
/// numa chave de teste do HKCU. Com ASMDBG_TEST_CLASSES e ASMDBG_TEST_INSTALL (tests/test_core_uninstall.py) grava
/// ali e deixa as chaves para o desinstalador apagar; sem elas usa uma chave propria e apaga no fim.</summary>
internal static partial class Program
{
    private static void TestSetupAsksForTheEula()
    {
        string text = SetupForm.EulaText();
        Has("Contrato de Licença de Usuário Final do asmdbg", text);
        Has("Eduardo Soares", text);
        if (text.Contains('#')) throw new Exception("marcas do markdown na EULA");
        if (SetupForm.CanInstall(true, false, false) || !SetupForm.CanInstall(true, true, false) || SetupForm.CanInstall(true, true, true)
            || SetupForm.CanInstall(false, true, false)) throw new Exception("instalar sem aceite");
        using var form = new SetupForm(@"C:\x") { StartPosition = FormStartPosition.Manual, Location = new Point(-4000, 0) };
        form.Show();
        Application.DoEvents();
        if (form.Controls.OfType<Button>().Single(b => b.Text == "Instalar").Enabled) throw new Exception("Instalar ligado ao abrir");
        if (form.Controls.OfType<CheckBox>().Single(c => c.Text.StartsWith("Li e aceito")).Checked) throw new Exception("aceite ja marcado");
        using var eula = SetupForm.EulaWindow();
        eula.StartPosition = FormStartPosition.Manual;
        eula.Location = new Point(-4000, 0);
        eula.Show();
        Application.DoEvents();
        if (Environment.GetEnvironmentVariable("ASMDBG_SETUP_SHOTS") is { } shots)
            foreach (var (window, name) in new (Form, string)[] { (form, "setup"), (eula, "eula") })
            {
                using var bmp = new Bitmap(window.Width, window.Height);
                window.DrawToBitmap(bmp, new Rectangle(Point.Empty, window.Size));
                bmp.Save(Path.Combine(shots, name + ".png"));
            }
    }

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
