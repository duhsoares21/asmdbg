using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Language servers no Modo Editor: aba Achados, correcoes rapidas, F12, usos, barra de status e a tela de configuracao.</summary>
public sealed partial class MainForm
{
    private const string BuildErrorsTip = "Erros e avisos do último build (nasm, gcc, ld); Enter ou duplo clique abre o arquivo na linha";

    private LanguageServerHost? _servers;

    /// <summary>Pergunta se os servers podem rodar na pasta (os testes trocam para nao abrir janela).</summary>
    internal Func<string, bool> AskTrust;

    private bool AskTrustDialog(string folder) => MessageBox.Show(this,
        $"Ligar os language servers em {folder}?\n\nEles dão autocompletar, erros e F12, e alguns executam código da própria pasta " +
        "(scripts de build, plugins, pacotes instalados nela). Responda Sim só se você confia no que está nela.\n\n" +
        "O Sim fica lembrado para esta pasta. Com Não, o editor funciona sem eles.",
        "Language servers", MessageBoxButtons.YesNo, MessageBoxIcon.Question) == DialogResult.Yes;

    private void StartLanguageServers(string folder)
    {
        StopLanguageServers();
        _servers = new LanguageServerHost(folder, f =>
        {
            if (Theme.IsTrusted(f)) return true;
            if (!AskTrust(f)) return false;
            Theme.TrustFolder(f);
            return true;
        }, Log);
        _servers.Changed += UpdateServerStatus;
        _servers.DiagnosticsChanged += ShowServerDiagnostics;
    }

    private void StopLanguageServers()
    {
        _servers?.Dispose();
        _servers = null;
        _lints.Clear();
        UpdateServerStatus();
    }

    private void UpdateServerStatus()
    {
        var (text, problem) = _servers?.StatusOf(CurrentView) ?? ("", false);
        _statusView.SetServer(text, problem);
    }

    /// <summary>Diagnostico de onde saiu cada linha da aba Achados.</summary>
    private readonly Dictionary<JsonObject, LspDiagnostic> _lints = new(ReferenceEqualityComparer.Instance);

    /// <summary>A aba Achados e as marcas dos editores, com o que os servers mandaram.</summary>
    private void ShowServerDiagnostics()
    {
        if (_servers == null) return;
        _lints.Clear();
        var findings = new JsonArray();
        foreach (var (path, d, suppressed) in _servers.Diagnostics)
        {
            var f = new JsonObject
            {
                ["id"] = d.Id, ["title"] = d.Source, ["source"] = d.Source, ["severity"] = d.Severity, ["path"] = path, ["message"] = d.Message.Replace("\r", ""),
                ["location"] = new JsonObject { ["file"] = _servers.NameOf(path), ["line"] = d.Line + 1 },
            };
            if (suppressed != null) (f["suppressed"], f["suppressed_local"]) = (suppressed, true);
            findings.Add(f);
            _lints[f] = d;
        }
        ApplyCheckResult(new JsonObject { ["findings"] = findings, ["suppress_file"] = _servers.Suppressions.FilePath });
    }

    // ───────────────────────── correcoes rapidas ─────────────────────────
    /// <summary>Ctrl+. : correcoes para o que ha na linha do cursor.</summary>
    private async Task ShowQuickFixes()
    {
        if (CurrentView is not { } view || _servers?.DocumentOf(view) is not { } document) return;
        int line = view.CaretLine - 1;
        await OfferQuickFixes(document, d => d.Line <= line && line <= Math.Max(d.Line, d.EndCol == 0 ? d.EndLine - 1 : d.EndLine));
    }

    private async Task FixFinding(JsonObject finding)
    {
        if (!_lints.TryGetValue(finding, out var wanted)) return;
        await OpenFinding(finding);
        if (CurrentView is { } view && _servers?.DocumentOf(view) is { } document) await OfferQuickFixes(document, wanted.Equals);
    }

    private async Task OfferQuickFixes(LanguageDocument document, Func<LspDiagnostic, bool> wanted)
    {
        var view = document.View;
        SetState("procurando correções…");
        var fixes = await document.QuickFixes(wanted);
        if (view.IsDisposed || CurrentView != view) return;
        if (fixes.Count == 0) { Announce("nenhuma correção rápida aqui"); return; }
        SetState($"{fixes.Count} correç{(fixes.Count == 1 ? "ão" : "ões")}");
        var menu = Theme.MakeMenu();
        foreach (var fix in fixes) Item(menu, Clip(fix.Title.Replace("\r", "").Replace('\n', ' ')).Replace("&", "&&"), () => _ = Guard(() => ApplyQuickFix(fix)));
        ShowFixMenu(menu, view, view.PointOf(view.CaretLine, view.CaretColumn) + new Size(0, Theme.S(20)));
    }

    /// <summary>Abre o menu de correcoes (os testes trocam para clicar nele).</summary>
    internal Action<ContextMenuStrip, Control, Point> ShowFixMenu = ShowMenu;

    private async Task ApplyQuickFix(QuickFix fix)
    {
        bool Changed() => fix.View.IsDisposed || fix.View.SourceText != fix.Text;
        var action = fix.Action;
        if (!Changed() && action["edit"] == null && action["command"] is not JsonValue && fix.Client.ResolvesActions
            && await fix.Client.Ask("codeAction/resolve", (JsonObject)action.DeepClone()) is JsonObject resolved) action = resolved;
        if (Changed()) { Announce("o texto mudou; peça a correção de novo"); return; }
        // Command solto (command = texto) ou CodeAction (edit e/ou command = objeto)
        var command = action["command"] is JsonValue ? action : action["command"] as JsonObject;
        bool done = action["edit"] is { } edit && await ApplyServerEdit(fix.Client, edit);
        if (command != null && (done || action["edit"] == null))
            done = await fix.Client.Execute(Lsp.Text(command["command"]), command["arguments"], e => ApplyServerEdit(fix.Client, e)) || done;
        Announce(done ? "aplicado: " + fix.Title : "a correção não pôde ser aplicada: " + fix.Title);
    }

    /// <summary>Aplica as trocas nos editores, abrindo os arquivos que faltarem; nada e salvo. Falso se nao da para aplicar todas.</summary>
    private async Task<bool> ApplyServerEdit(LanguageClient client, JsonNode? edit)
    {
        if (_servers == null || Lsp.WorkspaceEdits(edit) is not { Count: > 0 } files || files.Any(f => !File.Exists(f.Path))) return false;
        var back = _editorTabs.Selected;
        var targets = new List<(CodeView View, List<TextEdit> Edits)>();
        foreach (var (path, version, edits) in files)
        {
            if (await OpenFile(path, 0) is not { } view) return false;
            if (version is int v && _servers.DocumentOf(view)?.HasVersion(client, v) == false) return false;
            targets.Add((view, edits));
        }
        bool all = targets.All(t => t.View.ApplyEdits(t.Edits));
        if (back != null) _editorTabs.Select(back);
        return all;
    }

    /// <summary>F12 (definicao) e Shift+F12 (usos) no Modo Editor.</summary>
    private async Task NavigateWithServer(bool references)
    {
        if (CurrentView is not CodeView view || _servers == null) return;
        string key = references ? "Shift+F12" : "F12", provider = references ? "referencesProvider" : "definitionProvider";
        if (_servers.DocumentOf(view) is not { } document || !document.CanNavigate(provider))
        {
            string state = _servers.StatusOf(view).Text;
            Announce(ReadyName(view) is { } name ? $"{key}: o {name} não tem esse recurso" : $"{key} precisa de um language server" + (state.Length > 0 ? $" ({state})" : ""));
            return;
        }
        var from = (view.FilePath, view.CaretLine, view.CaretColumn);
        string word = view.WordAtCaret() ?? "";
        var found = references ? await document.References() : await document.Definition();
        if (view.IsDisposed || _servers == null) return;
        if (found.Count == 0) { Announce(references ? $"nenhum uso de {word} encontrado" : $"definição de {word} não encontrada"); return; }
        if (references) { ShowNavResults($"usos de {word}", found); SetState($"{found.Count} uso{(found.Count == 1 ? "" : "s")} de {word}"); return; }
        if (found.Count > 1) ShowNavResults($"definições de {word}", found);
        var (path, line, col, length) = found[0];
        if (!File.Exists(path)) { Announce("arquivo não encontrado: " + path); return; }
        _nav.Jump(from, (path, line, col));
        if (await OpenFile(path, 0) is not { } target) return;
        target.Select(line, col, length);
        target.Focus();
        SetState($"{word}: {Path.GetFileName(path)}:{line}" + (found.Count > 1 ? $" (+{found.Count - 1} na aba Busca)" : ""));

        string? ReadyName(CodeView v) => _servers.DocumentOf(v)?.Client is { State: ServerState.Ready } c ? c.Name : null;
    }

    private void ShowLanguageServers()
    {
        string? key = CurrentView is { } view ? ServerCatalog.For(view.FilePath, view.Language)?.Key : null;
        using var dlg = new LanguageServersDialog(_servers, key, async (server, progress) =>
        {
            if (_backend == null) { Log("[servers] asmdbg.exe não está rodando"); return false; }
            return await RunAsmdbg("servers install " + server, "[servers] ", progress) == 0;
        });
        dlg.ShowDialog(this);
    }
}
