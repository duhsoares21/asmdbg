using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Achados: menu do botao direito (suprimir de varios alcances, remover supressao, copiar) e
/// os suprimidos (escondidos por padrao, botao "suprimidos (n)" mostra esmaecidos).</summary>
public sealed partial class MainForm
{
    private bool _showSuppressed;
    private string? _suppressFile;
    private string SuppressName => EditorMode ? ".asmdbg/lints.json" : ".asmdbg/suppress.toml";

    private static bool IsSuppressed(JsonObject f) => f["suppressed"] != null;
    private IEnumerable<JsonObject> ActiveFindings => _findings.Where(f => !IsSuppressed(f));

    private void WireFindingsMenu()
    {
        _findingsList.MouseUp += (_, e) =>
        {
            if (e.Button == MouseButtons.Right && e.Y >= NeonGrid.HeaderH && _findingsList.SelectedRow?.Tag is JsonObject f)
                ShowFindingMenu(f, e.Location);
        };
    }

    /// <summary>Alcances de supressao oferecidos para o achado: (texto do menu, chave do [suppress], dica).</summary>
    public static List<(string Text, string Key, string Tip)> SuppressChoices(string id, string file, int line, string? function, string? subject)
    {
        string fe = PathOps.FnEscape(file);
        string name = Path.GetFileName(file);
        var list = new List<(string, string, string)>
        {
            ($"Suprimir {id} nesta linha ({name}:{line})", $"{fe}:{line}",
             "Vale só para esta linha: se o código mudar de lugar, a supressão deixa de pegar."),
        };
        if (!string.IsNullOrEmpty(subject) && !subject.Contains(',') && !subject.Contains(':') && subject != function)
            list.Add(($"Suprimir {id} para {subject} em {name}", $"{fe}:{subject}", $"Qualquer achado {id} sobre {subject} neste arquivo."));
        if (!string.IsNullOrEmpty(function) && !function.Contains(':'))
            list.Add(($"Suprimir {id} na função {function}", $"{fe}:{function}", $"Qualquer achado {id} dentro de {function}."));
        list.Add(($"Suprimir {id} em todo o arquivo {name}", $"{fe}:*", $"Qualquer achado {id} em {file}."));
        list.Add(($"Suprimir {id} no projeto inteiro", "*:*", $"A regra {id} deixa de valer neste projeto."));
        return list;
    }

    private void ShowFindingMenu(JsonObject f, Point at)
    {
        string id = f["id"]!.GetValue<string>();
        string file = f["location"]!["file"]!.GetValue<string>();
        int line = f["location"]!["line"]!.GetValue<int>();
        string? function = f["function"]?.GetValue<string>();
        string? subject = f["subject"]?.GetValue<string>();
        string message = f["message"]!.GetValue<string>();
        var menu = Theme.MakeMenu();
        menu.ShowItemToolTips = true;
        if (_lints.TryGetValue(f, out var lint))
        {
            if (!IsSuppressed(f)) Item(menu, "Correções rápidas…", () => _ = Guard(() => FixFinding(f)), keys: "Ctrl+.");
            if (WebBrowserLauncher.IsAddress(lint.Help)) Item(menu, $"Abrir a página da regra {id}", () => StartBrowser(lint.Help));
            menu.Items.Add(new ToolStripSeparator());
        }
        if (IsSuppressed(f))
        {
            string key = f["suppressed"]!.GetValue<string>();
            bool local = f["suppressed_local"]?.GetValue<bool>() == true;
            var rm = Item(menu, $"Remover supressão  ({key} = {id})", () => _ = Guard(() => Suppress(key, id, remove: true)), enabled: local);
            if (!local)
            {
                rm.ToolTipText = "Esta supressão está no [suppress] do asmdbg.toml; remova-a editando esse arquivo.";
                string toml = Path.Combine(_root ?? "", "asmdbg.toml");
                if (_root != null && File.Exists(toml)) Item(menu, "Abrir asmdbg.toml", () => _ = Guard(() => OpenFile(toml, 0)));
            }
        }
        else
            foreach (var (text, key, tip) in SuppressChoices(id, file, line, function, subject))
                Item(menu, text, () => _ = Guard(() => Suppress(key, id, remove: false))).ToolTipText = $"{key} = \"{id}\" · {tip}";
        menu.Items.Add(new ToolStripSeparator());
        Item(menu, "Ir para o código", () => _ = Guard(() => OpenFinding(f)));
        Item(menu, "Copiar mensagem", () => Clipboard.SetText(message));
        Item(menu, "Copiar ID", () => Clipboard.SetText(id));
        Item(menu, "Copiar arquivo:linha", () => Clipboard.SetText($"{file}:{line}"));
        menu.Items.Add(new ToolStripSeparator());
        int nSup = _findings.Count(IsSuppressed);
        // sem margem de icone o menu nao desenha a marca de "checked": o texto diz o que o clique faz
        Item(menu, $"{(_showSuppressed ? "Esconder" : "Mostrar")} suprimidos ({nSup})",
             () => { _showSuppressed = !_showSuppressed; UpdateSeverityBar(); RebuildFindingRows(); }, enabled: nSup > 0);
        if (_suppressFile != null && File.Exists(_suppressFile))
            Item(menu, $"Abrir arquivo de supressões ({SuppressName})", () => _ = Guard(() => OpenFile(_suppressFile, 0)));
        ShowMenu(menu, _findingsList, at);
    }

    private async Task Suppress(string key, string id, bool remove)
    {
        if (_servers != null) _servers.Suppress(key, id, remove);
        else if (_backend == null) return;
        else ApplyCheckResult(await _backend.Call("suppress", new { key, rule = id, remove }) as JsonObject);
        Log(remove ? $"[supressão] removida: \"{key}\" = \"{id}\"" : $"[supressão] \"{key}\" = \"{id}\" em {SuppressName}");
        _toast.Show(remove ? $"SUPRESSÃO REMOVIDA · {id}" : $"{id} SUPRIMIDO · {key}", 2400);
    }
}
