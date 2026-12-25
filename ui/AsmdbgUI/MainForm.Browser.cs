namespace AsmdbgUI;

/// <summary>Botao Navegador do Modo Editor: o endereco guardado para a pasta ou, sem ele, a pagina aberta no editor.</summary>
public sealed partial class MainForm
{
    private const string BrowserTip = "Abrir no navegador: o endereço do projeto ou, sem endereço, o .html atual; salva antes o que mudou (Ctrl+F5)";
    private const string AddressLabel = "Endereço (ex.: localhost:3000; vazio = o .html atual):";

    private readonly BarButton _btnBrowser, _btnBrowserPage;

    /// <summary>Pergunta o endereco (texto da pergunta, valor inicial); null = cancelado. Os testes trocam os dois.</summary>
    internal Func<string, string, string?> AskAddress;
    internal Action<string> StartBrowser = WebBrowserLauncher.Open;

    private Task OpenBrowser()
    {
        if (_editorFolder is not { } folder) return Task.CompletedTask;
        if (Theme.BrowserAddress(folder) is { } address) ShowInBrowser(address);
        else if (WebBrowserLauncher.IsPage(CurrentView?.FilePath)) return OpenPageInBrowser();
        else if (ChangeBrowserAddress() is { } chosen) ShowInBrowser(chosen);
        return Task.CompletedTask;
    }

    private Task OpenPageInBrowser()
    {
        if (CurrentView is { } view && WebBrowserLauncher.IsPage(view.FilePath)) ShowInBrowser(Lsp.UriOf(view.FilePath));
        else Announce("abra um arquivo .html para mostrar no navegador");
        return Task.CompletedTask;
    }

    private Task EditBrowserAddress()
    {
        if (ChangeBrowserAddress() is { } address) Announce("endereço do projeto: " + address);
        return Task.CompletedTask;
    }

    /// <summary>Pergunta e guarda o endereco da pasta; devolve o novo, ou null se cancelou ou apagou.</summary>
    private string? ChangeBrowserAddress()
    {
        string folder = _editorFolder!, label = AddressLabel, value = Theme.BrowserAddress(folder) ?? "";
        while (AskAddress(label, value) is { } typed)
        {
            string? address = WebBrowserLauncher.Normalize(typed);
            if (address != null || typed.Trim().Length == 0)
            {
                Theme.SetBrowserAddress(folder, address);
                if (address == null) Announce("sem endereço: o botão Navegador abre o .html atual");
                return address;
            }
            (label, value) = ("Endereço inválido; use http ou https:", typed);
        }
        return null;
    }

    private void ShowInBrowser(string target)
    {
        SaveAllDirty(); // o navegador e o servidor de desenvolvimento leem do disco
        UpdateEditorStatus();
        StartBrowser(target);
        Announce("navegador: " + (Lsp.PathOf(target) ?? target));
    }
}
