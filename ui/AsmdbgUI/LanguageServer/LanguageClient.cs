using System.Diagnostics;
using System.Text;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

public enum ServerState { Starting, Ready, Stopped }

/// <summary>Um language server rodando para uma pasta: processo, initialize, documentos abertos e diagnosticos. Os
/// eventos saem na thread que criou o objeto (a da janela).</summary>
public sealed class LanguageClient : IDisposable
{
    private readonly ServerCommand _command;
    private readonly string _root;
    private readonly SynchronizationContext _ui;
    private readonly Queue<string> _errors = new();           // ultimas linhas do stderr, para explicar uma queda
    private readonly Dictionary<string, (string Title, int? Percent)> _progress = [];
    private Process? _process;
    private JsonRpc? _rpc;
    private JsonNode _capabilities = new JsonObject();
    private bool _disposed;

    public LanguageClient(ServerInfo server, ServerCommand command, string root)
    {
        Server = server;
        _command = command;
        _root = root;
        _ui = SynchronizationContext.Current ?? new SynchronizationContext();
        Name = Path.GetFileNameWithoutExtension(command.File);
    }

    public ServerInfo Server { get; }
    public ServerCommand Command => _command;
    public string Name { get; }
    public ServerState State { get; private set; } = ServerState.Starting;
    /// <summary>Por que parou ("" enquanto roda).</summary>
    public string Failure { get; private set; } = "";
    /// <summary>Estado, para a barra de status e a lista de servers.</summary>
    public string StateText => State switch
    {
        ServerState.Starting => "iniciando…",
        ServerState.Stopped => "parou",
        _ when _progress.Count > 0 => _progress.Values.Last() is var p && p.Percent is int n ? $"{p.Title} {n}%" : p.Title + "…",
        _ => "pronto",
    };
    public IReadOnlyList<string> LastErrors { get { lock (_errors) return [.. _errors]; } }

    public event Action? StateChanged;
    /// <summary>Arquivo, lista e a versao do texto a que ela se refere, quando o server diz.</summary>
    public event Action<string, List<LspDiagnostic>, int?>? DiagnosticsPublished;
    /// <summary>O server pede que os diagnosticos sejam perguntados de novo.</summary>
    public event Action? DiagnosticsStale;

    // ───────────────────────── vida ─────────────────────────
    public async Task Start()
    {
        try
        {
            var psi = new ProcessStartInfo(_command.File)
            {
                RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
                UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = _root, StandardErrorEncoding = Encoding.UTF8,
            };
            foreach (string a in _command.Args) psi.ArgumentList.Add(a);
            psi.Environment["PATH"] = ServerCatalog.SearchPath(); // os .cmd do npm precisam achar o node
            _process = Process.Start(psi)!;
        }
        catch (Exception ex) when (ex is System.ComponentModel.Win32Exception or InvalidOperationException or IOException) { Stop(ex.Message); return; }
        _process.ErrorDataReceived += (_, e) =>
        {
            if (string.IsNullOrWhiteSpace(e.Data)) return;
            lock (_errors) { _errors.Enqueue(e.Data); if (_errors.Count > 20) _errors.Dequeue(); }
        };
        _process.BeginErrorReadLine();
        _rpc = new JsonRpc(_process.StandardOutput.BaseStream, _process.StandardInput.BaseStream) { Asked = Answer, AskedLater = AnswerLater };
        _rpc.Notified += OnNotification;
        _rpc.Closed += () => _ui.Post(_ => Stop(ExitText()), null);
        _rpc.Start();
        try
        {
            var result = await _rpc.Request("initialize", InitializeParams());
            if (_disposed || State == ServerState.Stopped) return;
            _capabilities = result?["capabilities"] ?? new JsonObject();
            _rpc.Notify("initialized", new JsonObject());
            State = ServerState.Ready;
            StateChanged?.Invoke();
        }
        catch (RpcException ex) { Stop(ex.Message); }
    }

    private string ExitText()
    {
        if (_process is not { } process) return ""; // fechado por nos
        try { return process.WaitForExit(500) ? $"terminou com o código {process.ExitCode}" : "fechou a conversa"; }
        catch (InvalidOperationException) { return "terminou"; }
    }

    private void Stop(string why)
    {
        if (_disposed || State == ServerState.Stopped) return;
        State = ServerState.Stopped;
        Failure = why;
        _progress.Clear();
        End();
        StateChanged?.Invoke();
    }

    /// <summary>shutdown + exit; o que nao sair em 2 s e encerrado, com os filhos. Nao espera.</summary>
    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        End();
    }

    /// <summary>Termina quando o processo se foi.</summary>
    public Task Ended { get; private set; } = Task.CompletedTask;

    private void End()
    {
        if (_process is not { } process) return;
        var rpc = _rpc;
        bool polite = State == ServerState.Ready;
        _process = null;
        Ended = Task.Run(async () =>
        {
            try
            {
                if (polite && rpc != null)
                {
                    using var limit = new CancellationTokenSource(1500);
                    try { await rpc.Request("shutdown", null, limit.Token); }
                    catch (Exception ex) when (ex is RpcException or OperationCanceledException) { }
                    rpc.Notify("exit", null);
                }
                rpc?.Dispose();
                using var wait = new CancellationTokenSource(polite ? 500 : 0);
                try { await process.WaitForExitAsync(wait.Token); }
                catch (OperationCanceledException) { process.Kill(entireProcessTree: true); }
            }
            catch (Exception ex) when (ex is InvalidOperationException or System.ComponentModel.Win32Exception or AggregateException) { }
            finally { process.Dispose(); }
        });
    }

    private JsonObject InitializeParams()
    {
        string uri = Lsp.UriOf(_root);
        // so o que o asmdbg usa. Sem "diagnostic": assim o server manda os erros sozinho, menos o que so sabe responder
        var capabilities = JsonNode.Parse("""
            {
              "workspace": {"workspaceFolders": true, "configuration": false, "applyEdit": true, "workspaceEdit": {"documentChanges": true}},
              "window": {"workDoneProgress": true},
              "general": {"positionEncodings": ["utf-16"]},
              "textDocument": {
                "synchronization": {"didSave": true},
                "publishDiagnostics": {"versionSupport": true},
                "completion": {
                  "contextSupport": true,
                  "completionItem": {"snippetSupport": false, "labelDetailsSupport": true, "resolveSupport": {"properties": ["additionalTextEdits"]}}
                },
                "hover": {"contentFormat": ["markdown", "plaintext"]},
                "signatureHelp": {"contextSupport": true, "signatureInformation": {"activeParameterSupport": true, "parameterInformation": {"labelOffsetSupport": true}}},
                "definition": {"linkSupport": true},
                "references": {},
                "codeAction": {
                  "codeActionLiteralSupport": {"codeActionKind": {"valueSet": ["quickfix"]}},
                  "isPreferredSupport": true, "disabledSupport": true, "dataSupport": true, "resolveSupport": {"properties": ["edit"]}
                }
              }
            }
            """)!;
        capabilities["textDocument"]!["completion"]!["completionItem"]!["snippetSupport"] = Server.Snippets;
        capabilities["workspace"]!["configuration"] = Server.Settings != null;
        return new JsonObject
        {
            ["processId"] = Environment.ProcessId,
            ["clientInfo"] = new JsonObject { ["name"] = "asmdbg" },
            ["rootPath"] = _root,
            ["rootUri"] = uri,
            ["workspaceFolders"] = Folders(),
            ["capabilities"] = capabilities,
        };
    }

    private JsonArray Folders() => [new JsonObject { ["uri"] = Lsp.UriOf(_root), ["name"] = ProjectTree.NameOf(_root) }];

    // ───────────────────────── o que vem do server (thread de leitura) ─────────────────────────
    private JsonNode? Answer(string method, JsonNode? p) => method switch
    {
        "workspace/diagnostic/refresh" => Refresh(),
        // um null por item = "sem configuracao"
        "workspace/configuration" => new JsonArray((p?["items"] as JsonArray ?? []).Select(_ => (JsonNode?)Server.Settings?.Invoke(_root)).ToArray()),
        "workspace/workspaceFolders" => Folders(),
        "client/registerCapability" or "client/unregisterCapability" or "window/workDoneProgress/create" or "window/showMessageRequest" => null,
        _ => throw new RpcException(RpcException.MethodNotFound, "o asmdbg nao tem " + method),
    };

    private Func<JsonNode?, Task<bool>>? _applyEdit;

    /// <summary>workspace/applyEdit: so vale durante um comando que o usuario escolheu; quem aplica e a janela.</summary>
    private Task<JsonNode?>? AnswerLater(string method, JsonNode? p)
    {
        if (method != "workspace/applyEdit") return null;
        var done = new TaskCompletionSource<JsonNode?>(TaskCreationOptions.RunContinuationsAsynchronously);
        _ui.Post(async _ =>
        {
            bool applied = false;
            try { applied = !_disposed && _applyEdit is { } apply && await apply(p?["edit"]); }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or BackendException) { }
            done.TrySetResult(new JsonObject { ["applied"] = applied });
        }, null);
        return done.Task;
    }

    private JsonNode? Refresh()
    {
        _ui.Post(_ => { if (!_disposed) DiagnosticsStale?.Invoke(); }, null);
        return null;
    }

    private void OnNotification(string method, JsonNode? p)
    {
        if (method == "textDocument/publishDiagnostics")
        {
            if (Lsp.PathOf(Lsp.Text(p?["uri"])) is not { } path) return;
            var list = Lsp.Diagnostics(p!["diagnostics"]);
            int? version = p["version"] is JsonValue n && n.TryGetValue(out int v) ? v : null;
            _ui.Post(_ => { if (!_disposed && State != ServerState.Stopped) DiagnosticsPublished?.Invoke(path, list, version); }, null);
        }
        else if (method == "$/progress" && p?["value"] is JsonObject value)
        {
            string token = p["token"]?.ToString() ?? "", kind = Lsp.Text(value["kind"]), title = Lsp.Text(value["title"]);
            int? percent = value["percentage"] is JsonValue n && n.TryGetValue(out double d) ? (int)d : null;
            _ui.Post(_ =>
            {
                if (_disposed) return;
                string before = StateText;
                if (kind == "end") _progress.Remove(token);
                else if (kind == "begin") _progress[token] = (title, percent);
                else if (_progress.TryGetValue(token, out var old)) _progress[token] = (old.Title, percent ?? old.Percent);
                if (StateText != before) StateChanged?.Invoke();
            }, null);
        }
    }

    // ───────────────────────── o que vai para o server ─────────────────────────
    /// <summary>Sem os espacos: a lista aberta depois de um espaco faria o Enter seguinte aceitar um item sem querer.</summary>
    public string[] CompletionTriggers => Strings(_capabilities["completionProvider"]?["triggerCharacters"]).Where(t => !string.IsNullOrWhiteSpace(t)).ToArray();
    public string[] SignatureTriggers =>
        [.. Strings(_capabilities["signatureHelpProvider"]?["triggerCharacters"]), .. Strings(_capabilities["signatureHelpProvider"]?["retriggerCharacters"])];
    public bool ResolvesCompletion => _capabilities["completionProvider"]?["resolveProvider"] is JsonValue v && v.TryGetValue(out bool yes) && yes;

    public bool ResolvesActions => _capabilities["codeActionProvider"]?["resolveProvider"] is JsonValue v && v.TryGetValue(out bool yes) && yes;

    /// <summary>Roda no server um comando que ele declarou; as edicoes que ele pedir enquanto isso passam por `apply`.
    /// Falso se o comando nao e dele ou falhou.</summary>
    public async Task<bool> Execute(string command, JsonNode? arguments, Func<JsonNode?, Task<bool>> apply)
    {
        if (_rpc == null || State != ServerState.Ready || _applyEdit != null || !Strings(_capabilities["executeCommandProvider"]?["commands"]).Contains(command)) return false;
        bool allApplied = true;
        _applyEdit = async edit => { bool ok = await apply(edit); allApplied &= ok; return ok; };
        using var limit = new CancellationTokenSource(10_000);
        try { await _rpc.Request("workspace/executeCommand", new JsonObject { ["command"] = command, ["arguments"] = arguments?.DeepClone() ?? new JsonArray() }, limit.Token); }
        catch (Exception ex) when (ex is RpcException or OperationCanceledException) { return false; }
        finally { _applyEdit = null; }
        return allApplied;
    }

    /// <summary>O server declarou o recurso ("hoverProvider": true ou um objeto).</summary>
    public bool Has(string provider) => State == ServerState.Ready && _capabilities[provider] is { } c && !(c is JsonValue v && v.TryGetValue(out bool yes) && !yes);

    private static string[] Strings(JsonNode? list) => (list as JsonArray ?? []).Select(Lsp.Text).Where(s => s.Length > 0).ToArray();

    /// <summary>Pedido ao server; null se ele nao esta pronto, recusou ou o pedido foi cancelado.</summary>
    public async Task<JsonNode?> Ask(string method, JsonObject parameters, CancellationToken cancel = default)
    {
        if (_rpc == null || State != ServerState.Ready) return null;
        try { return await _rpc.Request(method, parameters, cancel); }
        catch (Exception ex) when (ex is RpcException or OperationCanceledException) { return null; }
    }

    public void Tell(string method, JsonObject parameters)
    {
        if (State == ServerState.Ready && !_disposed) _rpc?.Notify(method, parameters);
    }
}
