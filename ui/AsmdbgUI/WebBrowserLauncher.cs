using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Abre enderecos e paginas do disco no navegador padrao do Windows.</summary>
internal static partial class WebBrowserLauncher
{
    /// <summary>Arquivo que o navegador mostra como pagina.</summary>
    public static bool IsPage(string? path) => path != null && Path.GetExtension(path).ToLowerInvariant() is ".html" or ".htm" or ".xhtml" or ".svg";

    /// <summary>Endereco http(s) que veio pronto de fora.</summary>
    public static bool IsAddress(string text) => Uri.TryCreate(text, UriKind.Absolute, out var uri) && (uri.Scheme == Uri.UriSchemeHttp || uri.Scheme == Uri.UriSchemeHttps);

    /// <summary>Endereco http(s) completo do que foi digitado ("3000", "localhost:3000/x", "site.com"), ou null se nao for um.
    /// Sem esquema: http para a propria maquina, a rede local e quem traz porta; https para o resto.</summary>
    public static string? Normalize(string typed)
    {
        string text = typed.Trim();
        if (text.Length == 0 || text.Any(c => char.IsWhiteSpace(c) || char.IsControl(c) || c is '\\' or '"')) return null;
        if (JustPort().IsMatch(text)) text = "localhost:" + text.TrimStart(':');
        if (!text.Contains("://"))
        {
            if (Drive().IsMatch(text)) return null;
            if (!Uri.TryCreate("http://" + text, UriKind.Absolute, out var guess)) return null;
            bool secure = guess.HostNameType == UriHostNameType.Dns && guess.Host.Contains('.') && guess.IsDefaultPort
                && !guess.Host.EndsWith(".localhost", StringComparison.OrdinalIgnoreCase) && !guess.Host.EndsWith(".local", StringComparison.OrdinalIgnoreCase);
            text = (secure ? "https://" : "http://") + text;
        }
        return Uri.TryCreate(text, UriKind.Absolute, out var uri) && uri.Host.Length > 0 && uri.UserInfo.Length == 0 && (uri.Scheme == Uri.UriSchemeHttp || uri.Scheme == Uri.UriSchemeHttps)
            ? uri.AbsoluteUri : null;
    }

    [GeneratedRegex(@"^:?\d{1,5}(/|$)")]
    private static partial Regex JustPort();

    [GeneratedRegex(@"^[A-Za-z]:(/|$)")]
    private static partial Regex Drive();

    /// <summary>Abre `target` (http, https ou file). Um file: vai direto ao programa do navegador, porque o .html pode
    /// estar associado a um editor de texto.</summary>
    public static void Open(string target)
    {
        var start = new ProcessStartInfo(target) { UseShellExecute = true };
        if (target.StartsWith("file:", StringComparison.OrdinalIgnoreCase) && DefaultProgram() is { } program)
            start = new ProcessStartInfo(program, target) { UseShellExecute = true }; // endereco ja escapado: sem espaco nem aspas
        Process.Start(start)?.Dispose();
    }

    /// <summary>Executavel do navegador padrao, ou null se o Windows ainda nao tem um escolhido.</summary>
    internal static string? DefaultProgram()
    {
        const int executable = 2; // ASSOCSTR_EXECUTABLE
        var path = new StringBuilder(1024);
        uint length = (uint)path.Capacity;
        if (AssocQueryString(0, executable, "http", "open", path, ref length) != 0) return null;
        string program = path.ToString();
        return File.Exists(program) && !Path.GetFileName(program).Equals("OpenWith.exe", StringComparison.OrdinalIgnoreCase)
            && !Path.GetFileName(program).Equals("LaunchWinApp.exe", StringComparison.OrdinalIgnoreCase) ? program : null;
    }

    [DllImport("shlwapi.dll", CharSet = CharSet.Unicode, EntryPoint = "AssocQueryStringW")]
    private static extern int AssocQueryString(uint flags, int what, string association, string? verb, StringBuilder result, ref uint length);
}
