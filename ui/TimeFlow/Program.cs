using AsmdbgUI;

namespace TimeFlow;

internal static class Program
{
    /// <summary>TimeFlow.exe [arquivo.tflow]: abre a gravacao (ou a janela vazia, com \"Abrir gravacao...\").
    /// TimeFlow.exe --live PROGRAMA [--ring MB] [--screen 30|60|0] [-- ARGUMENTOS]: grava ao vivo um programa x86-64
    /// compilado para o TimeFlow (o asmdbg chama assim depois de \"timeflow build\").</summary>
    [STAThread]
    private static void Main(string[] args)
    {
        Application.SetUnhandledExceptionMode(UnhandledExceptionMode.CatchException);
        Application.ThreadException += (_, e) => Report(e.Exception);
        AppDomain.CurrentDomain.UnhandledException += (_, e) => Report(e.ExceptionObject as Exception);
        Application.SetHighDpiMode(HighDpiMode.PerMonitorV2);
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) Theme.Init(g.DpiX);
        var live = LiveStart.Parse(args);
        Application.Run(live != null ? new TimeFlowForm(null, live) : new TimeFlowForm(args.Length > 0 ? args[0] : null));
    }



    private static void Report(Exception? ex)
    {
        string text = ex?.ToString() ?? "erro desconhecido";
        try { File.AppendAllText(Path.Combine(Path.GetTempPath(), "asmdbg-timeflow.log"), $"{DateTime.Now}{Environment.NewLine}{text}{Environment.NewLine}{Environment.NewLine}"); }
        catch (IOException) { }
        MessageBox.Show(ex?.Message ?? text, "TimeFlow - erro", MessageBoxButtons.OK, MessageBoxIcon.Error);
    }
}
