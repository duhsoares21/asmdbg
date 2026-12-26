namespace AsmdbgSetup;

/// <summary>asmdbg-setup.exe [/S] [/D=pasta] [/noshortcut]. /S vale como aceite da EULA (LICENSE.md). A desinstalacao e o uninstall.exe (nucleo em C,
/// core/uninstall.c) que o pacote poe na pasta instalada.</summary>
internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        bool silent = args.Any(a => a.Equals("/S", StringComparison.OrdinalIgnoreCase));
        bool shortcut = !args.Any(a => a.Equals("/noshortcut", StringComparison.OrdinalIgnoreCase));
        string dir = args.FirstOrDefault(a => a.StartsWith("/D=", StringComparison.OrdinalIgnoreCase))?[3..]
                     ?? Installer.InstalledDir() ?? Installer.DefaultDir;
        try
        {
            if (silent)
            {
                Installer.Install(dir, shortcut);
                return 0;
            }
            ApplicationConfiguration.Initialize();
            Application.Run(new SetupForm(dir));
            return 0;
        }
        catch (Exception ex)
        {
            if (silent) { Console.Error.WriteLine(ex.Message); return 1; }
            MessageBox.Show(ex.Message, "asmdbg", MessageBoxButtons.OK, MessageBoxIcon.Error);
            return 1;
        }
    }
}
