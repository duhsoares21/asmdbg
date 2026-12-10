namespace AsmdbgUI;

internal static class Program
{
    [STAThread]
    private static void Main(string[] args)
    {
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException += (_, e) => Report(e.Exception);
        AppDomain.CurrentDomain.UnhandledException += (_, e) => Report(e.ExceptionObject as Exception);
        ApplicationConfiguration.Initialize();
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) Theme.Init(g.DpiX);
        Application.Run(new MainForm(args));
    }

    private static void Report(Exception? ex)
    {
        string text = ex?.ToString() ?? "erro desconhecido";
        try { File.AppendAllText(Path.Combine(Path.GetTempPath(), "asmdbg-ui.log"), $"{DateTime.Now}{Environment.NewLine}{text}{Environment.NewLine}{Environment.NewLine}"); }
        catch (IOException) { }
        MessageBox.Show(ex?.Message ?? text, "asmdbg - erro", MessageBoxButtons.OK, MessageBoxIcon.Error);
    }
}
