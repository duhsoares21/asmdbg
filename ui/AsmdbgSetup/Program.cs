namespace AsmdbgSetup;

/// <summary>asmdbg-setup.exe [/S] [/D=pasta] [/noshortcut] | uninstall.exe /uninstall [/S] [/purge]</summary>
internal static class Program
{
    [STAThread]
    private static int Main(string[] args)
    {
        bool silent = args.Any(a => a.Equals("/S", StringComparison.OrdinalIgnoreCase));
        bool uninstall = args.Any(a => a.Equals("/uninstall", StringComparison.OrdinalIgnoreCase));
        bool purge = args.Any(a => a.Equals("/purge", StringComparison.OrdinalIgnoreCase));
        bool shortcut = !args.Any(a => a.Equals("/noshortcut", StringComparison.OrdinalIgnoreCase));
        string dir = args.FirstOrDefault(a => a.StartsWith("/D=", StringComparison.OrdinalIgnoreCase))?[3..]
                     ?? (uninstall ? Installer.InstalledDir() ?? AppContext.BaseDirectory : Installer.DefaultDir);
        try
        {
            if (silent)
            {
                if (uninstall) Installer.Uninstall(dir, purge);
                else Installer.Install(dir, shortcut);
                return 0;
            }
            ApplicationConfiguration.Initialize();
            Application.Run(new SetupForm(uninstall, dir));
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
