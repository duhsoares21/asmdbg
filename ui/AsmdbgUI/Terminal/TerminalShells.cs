namespace AsmdbgUI;

/// <summary>Um shell instalado que pode abrir num terminal.</summary>
internal sealed record TerminalShell(string Name, string Program, string Arguments)
{
    public string CommandLine => Arguments.Length > 0 ? $"\"{Program}\" {Arguments}" : $"\"{Program}\"";
}

internal static class TerminalShells
{
    /// <summary>Os shells desta maquina, na ordem em que aparecem no menu; o primeiro e o do botao +.</summary>
    public static IReadOnlyList<TerminalShell> Find() => Find(
        Environment.GetEnvironmentVariable("PATH") ?? "",
        Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles),
        Environment.SystemDirectory, File.Exists);

    internal static IReadOnlyList<TerminalShell> Find(string path, string programFiles, string system, Func<string, bool> exists)
    {
        // o PowerShell 7 da Microsoft Store so aparece no PATH; o do instalador tem pasta fixa
        var core = path.Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
            .Select(folder => folder.Trim('"')).Where(Path.IsPathFullyQualified)
            .Append(Path.Combine(programFiles, "PowerShell", "7"))
            .Select(folder => Path.Combine(folder, "pwsh.exe")).FirstOrDefault(exists);
        var shells = new List<TerminalShell>();
        if (core != null) shells.Add(new("PowerShell 7", core, "-NoLogo"));
        string windows = Path.Combine(system, "WindowsPowerShell", "v1.0", "powershell.exe"), cmd = Path.Combine(system, "cmd.exe");
        if (exists(windows)) shells.Add(new("Windows PowerShell", windows, "-NoLogo"));
        if (exists(cmd)) shells.Add(new("CMD", cmd, ""));
        return shells;
    }
}
