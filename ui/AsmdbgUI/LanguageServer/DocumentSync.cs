using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>O texto de um editor num server: abre, manda o que mudou, fecha e pergunta os diagnosticos.</summary>
internal sealed class DocumentSync(CodeView view, LanguageServerHost host)
{
    private bool _pending;
    private CancellationTokenSource? _pullCancel;

    public LanguageClient? Client { get; private set; }
    public bool IsOpen { get; private set; }
    /// <summary>Caminho com que o arquivo foi aberto no server.</summary>
    public string Path { get; private set; } = view.FilePath;
    /// <summary>Versao do texto que o server tem.</summary>
    public int Version { get; private set; }

    public bool Can(string provider) => IsOpen && Client?.Has(provider) == true;

    public JsonObject Identifier() => new() { ["uri"] = Lsp.UriOf(Path) };

    public void Use(LanguageClient? client)
    {
        if (Client == client) return;
        Close();
        Client = client;
        if (client?.State == ServerState.Ready) Open();
    }

    public void Open()
    {
        if (Client == null || IsOpen) return;
        Path = view.FilePath;
        IsOpen = true;
        _pending = false;
        Client.Tell("textDocument/didOpen", new JsonObject
        {
            ["textDocument"] = new JsonObject
            {
                ["uri"] = Lsp.UriOf(Path), ["languageId"] = ServerCatalog.LanguageId(Path, view.Language), ["version"] = ++Version, ["text"] = view.SourceText,
            },
        });
        _ = Pull();
    }

    public void Close()
    {
        if (!IsOpen) return;
        IsOpen = _pending = false;
        _pullCancel?.Cancel();
        if (Client == null) return;
        host.SetPulled(Client, Path, [], null);
        Client.Tell("textDocument/didClose", new JsonObject { ["textDocument"] = Identifier() });
    }

    public void Changed() => _pending = IsOpen;

    /// <summary>Manda o que mudou; antes de qualquer pedido, para as posicoes valerem.</summary>
    public void Flush()
    {
        if (!IsOpen || !_pending) return;
        _pending = false;
        var document = Identifier();
        document["version"] = ++Version;
        Client?.Tell("textDocument/didChange", new JsonObject
        {
            ["textDocument"] = document, ["contentChanges"] = new JsonArray(new JsonObject { ["text"] = view.SourceText }),
        });
        _ = Pull();
    }

    public void Saved()
    {
        Flush();
        if (IsOpen) Client?.Tell("textDocument/didSave", new JsonObject { ["textDocument"] = Identifier(), ["text"] = view.SourceText });
    }

    /// <summary>Server que so da os erros quando perguntado (TypeScript 7, ESLint); os outros mandam sozinhos.</summary>
    public async Task Pull()
    {
        if (!Can("diagnosticProvider")) return;
        _pullCancel?.Cancel();
        _pullCancel = new CancellationTokenSource();
        var (client, path, version, cancel) = (Client!, Path, Version, _pullCancel.Token);
        var result = await client.Ask("textDocument/diagnostic", new JsonObject { ["textDocument"] = Identifier() }, cancel);
        if (cancel.IsCancellationRequested || !IsOpen || Client != client || Path != path || result?["items"] is not JsonArray items) return;
        host.SetPulled(client, path, Lsp.Diagnostics(items), version);
    }

    /// <summary>Espera um pouco pelos diagnosticos do texto atual; falso se os guardados ainda sao de um texto anterior.</summary>
    public async Task<bool> UpToDate()
    {
        Flush();
        for (int i = 0; i < 40 && Stale; i++) await Task.Delay(50);
        return !Stale;
    }

    private bool Stale => IsOpen && Client != null && host.VersionOf(Client, Path) is int seen && seen < Version;
}
