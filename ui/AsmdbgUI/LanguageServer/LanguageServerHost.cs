using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Language servers da pasta aberta no Modo Editor: liga um por linguagem quando o primeiro arquivo dela abre e
/// guarda os diagnosticos de todos.</summary>
public sealed class LanguageServerHost : IDisposable
{
    /// <summary>O que um server mandou e o que respondeu sobre um arquivo; alguns fazem os dois, com partes repetidas.
    /// Version = texto a que o mais novo se refere, se o server diz.</summary>
    private sealed record FileDiagnostics(LanguageClient Client, IReadOnlyList<LspDiagnostic> Sent, IReadOnlyList<LspDiagnostic> Pulled, int? Version)
    {
        public IReadOnlyList<LspDiagnostic> All { get; } = [.. Sent.Concat(Pulled).Distinct()];
    }

    private readonly string _folder;
    private readonly Action<string> _log;
    private readonly Func<string, bool> _trust;
    private readonly Dictionary<string, LanguageClient> _clients = [];
    private readonly List<LanguageDocument> _documents = [];
    private readonly Dictionary<string, List<FileDiagnostics>> _diagnostics = new(StringComparer.OrdinalIgnoreCase);
    private readonly List<Task> _ending = [];
    private bool? _trusted;
    private bool _disposed;

    /// <param name="trust">Pergunta (uma vez) se os servers podem rodar nesta pasta.</param>
    public LanguageServerHost(string folder, Func<string, bool> trust, Action<string> log)
    {
        (_folder, _trust, _log) = (folder, trust, log);
        Suppressions = new LintSuppressions(folder);
        if (Suppressions.Error.Length > 0) _log($"[servers] {Suppressions.FilePath}: {Suppressions.Error}");
        Loading = Refresh();
    }

    /// <summary>Servers que o asmdbg baixa; vazio ate o asmdbg.exe responder.</summary>
    public IReadOnlyList<ServerDownload> Downloads { get; private set; } = [];
    public Task Loading { get; private set; }
    public IReadOnlyCollection<LanguageClient> Clients => _clients.Values;
    public string Folder => _folder;

    /// <summary>Estado de um server ou do arquivo na tela mudou.</summary>
    public event Action? Changed;
    public event Action? DiagnosticsChanged;

    public LintSuppressions Suppressions { get; }

    /// <summary>Todos os diagnosticos, por arquivo e linha; Suppressed = chave que esconde, ou null.</summary>
    public IEnumerable<(string Path, LspDiagnostic Diagnostic, string? Suppressed)> Diagnostics => _diagnostics.Keys.Order(StringComparer.OrdinalIgnoreCase)
        .SelectMany(path => AllOf(path).OrderBy(d => (d.Line, d.Col)).Select(d => (path, d, Suppressions.KeyFor(NameOf(path), d.Line + 1, d.Id))));

    /// <summary>Os de um arquivo, sem os suprimidos.</summary>
    public IReadOnlyList<LspDiagnostic> DiagnosticsOf(string path) => AllOf(path).Where(d => !IsSuppressed(path, d)).ToList();

    internal IEnumerable<LspDiagnostic> DiagnosticsFrom(LanguageClient client, string path) => (Of(client, path)?.All ?? []).Where(d => !IsSuppressed(path, d));
    internal int? VersionOf(LanguageClient client, string path) => Of(client, path)?.Version;

    private bool IsSuppressed(string path, LspDiagnostic d) => Suppressions.KeyFor(NameOf(path), d.Line + 1, d.Id) != null;
    private FileDiagnostics? Of(LanguageClient client, string path) => _diagnostics.GetValueOrDefault(path)?.Find(f => f.Client == client);
    private List<LspDiagnostic> AllOf(string path) => _diagnostics.TryGetValue(path, out var list) ? list.OrderBy(f => f.Client.Server.Lint).SelectMany(f => f.All).ToList() : [];

    /// <summary>Nome do arquivo nas listas e nas supressoes: relativo a pasta, com /.</summary>
    public string NameOf(string path) => (PathOps.IsUnder(path, _folder) ? Path.GetRelativePath(_folder, path) : path).Replace('\\', '/');

    public void Suppress(string key, string id, bool remove)
    {
        Suppressions.Set(key, id, remove);
        DiagnosticsChanged?.Invoke();
    }

    /// <summary>O arquivo de supressoes pode ter mudado no disco.</summary>
    public void ReloadSuppressions()
    {
        if (_disposed || !Suppressions.Reload()) return;
        if (Suppressions.Error.Length > 0) _log($"[servers] {Suppressions.FilePath}: {Suppressions.Error}");
        DiagnosticsChanged?.Invoke();
    }

    /// <summary>Procura de novo os servers baixados e liga os arquivos abertos que estavam sem um.</summary>
    public async Task Refresh()
    {
        Downloads = await ServerCatalog.LoadDownloads();
        if (_disposed) return;
        foreach (var d in _documents.ToList()) Connect(d);
        Changed?.Invoke();
    }

    /// <summary>Editor recem-aberto: segue ligado ao server ate fechar (Dispose do CodeView).</summary>
    public LanguageDocument Attach(CodeView view)
    {
        var document = new LanguageDocument(view, this);
        _documents.Add(document);
        if (Loading.IsCompleted) Connect(document);
        return document;
    }

    public LanguageDocument? DocumentOf(CodeView? view) => _documents.FirstOrDefault(d => d.View == view);

    internal void Detach(LanguageDocument document) => _documents.Remove(document);

    /// <summary>Liga o arquivo aos servers dele que existem: o da linguagem e o de lint.</summary>
    internal void Connect(LanguageDocument document)
    {
        foreach (var server in document.Servers.ToList()) Connect(document, server);
    }

    private void Connect(LanguageDocument document, ServerInfo server)
    {
        if (_disposed || document.ClientOf(server) != null) return;
        if (!_clients.TryGetValue(server.Key, out var client))
        {
            var choice = Theme.ServerChoiceOf(server.Key);
            if (choice is { Off: true } || ServerCatalog.Find(server, choice, Downloads) is not { } command || !IsTrusted()) return;
            // com a pergunta na tela, este arquivo pode ter fechado ou o server ja ter ligado por outro
            if (!_documents.Contains(document)) return;
            if (!_clients.TryGetValue(server.Key, out client)) client = StartClient(server, command);
        }
        if (client.State != ServerState.Stopped) document.Use(server, client);
    }

    private bool IsTrusted()
    {
        if (_trusted is { } known) return known;
        _trusted = false; // outro arquivo que abra com a pergunta na tela nao pergunta de novo
        _trusted = _trust(_folder);
        if (_disposed || _trusted == false) return false;
        foreach (var d in _documents.ToList()) Connect(d);
        return true;
    }

    private LanguageClient StartClient(ServerInfo server, ServerCommand command)
    {
        var client = new LanguageClient(server, command, _folder);
        _clients[server.Key] = client;
        client.StateChanged += () => OnState(client);
        client.DiagnosticsPublished += (path, list, version) => Store(path, new FileDiagnostics(client, list, Of(client, path)?.Pulled ?? [], version));
        client.DiagnosticsStale += () => PullAll(client);
        _log($"[{client.Name}] {command.File} {ArgLine.Join(command.Args)}");
        _ = client.Start();
        return client;
    }

    private void OnState(LanguageClient client)
    {
        if (_disposed) return;
        if (client.State == ServerState.Ready)
            foreach (var d in _documents) d.Open(client);
        else if (client.State == ServerState.Stopped)
        {
            Release(client);
            _log($"[{client.Name}] parou: {client.Failure}");
            foreach (string line in client.LastErrors) _log($"[{client.Name}] {line}");
        }
        Changed?.Invoke();
    }

    /// <summary>Solta os arquivos do server e esquece o que ele disse.</summary>
    private void Release(LanguageClient client)
    {
        foreach (var d in _documents.Where(d => d.ClientOf(client.Server) == client)) d.Use(client.Server, null);
        Forget(client);
    }

    private void Forget(LanguageClient client)
    {
        bool any = false;
        foreach (var (path, list) in _diagnostics.ToList())
        {
            any |= list.RemoveAll(f => f.Client == client) > 0;
            if (list.Count == 0) _diagnostics.Remove(path);
        }
        if (any) DiagnosticsChanged?.Invoke();
    }

    internal void SetPulled(LanguageClient client, string path, List<LspDiagnostic> list, int? version) =>
        Store(path, new FileDiagnostics(client, Of(client, path)?.Sent ?? [], list, version));

    private void Store(string path, FileDiagnostics found)
    {
        if (_disposed) return;
        var before = AllOf(path);
        if (!_diagnostics.TryGetValue(path, out var list)) _diagnostics[path] = list = [];
        list.RemoveAll(f => f.Client == found.Client);
        // vazio com versao fica: diz que o texto atual ja foi conferido
        if (found.All.Count > 0 || found.Version != null) list.Add(found);
        if (list.Count == 0) _diagnostics.Remove(path);
        if (!before.SequenceEqual(AllOf(path))) DiagnosticsChanged?.Invoke();
    }

    private void PullAll(LanguageClient client)
    {
        foreach (var d in _documents.ToList()) d.PullDiagnostics(client);
    }

    /// <summary>Encerra o server e liga de novo, com o comando que valer agora.</summary>
    public void Restart(ServerInfo server)
    {
        if (_trusted == false) _trusted = null; // pedir para ligar de novo volta a perguntar
        Reconnect(server);
    }

    private void Reconnect(ServerInfo server)
    {
        if (_clients.Remove(server.Key, out var client))
        {
            Release(client);
            End(client);
        }
        foreach (var d in _documents.ToList()) Connect(d);
        Changed?.Invoke();
    }

    /// <summary>Arquivo gravado: varios servers so conferem o projeto inteiro nessa hora.</summary>
    public void Saved(CodeView view)
    {
        if (DocumentOf(view) is { } document)
        {
            document.Saved();
            // os outros arquivos abertos podem depender deste
            foreach (var client in _clients.Values.Where(c => document.ClientOf(c.Server) == c).ToList()) PullAll(client);
        }
        // as regras do lint mudaram; o server so as le de novo se for avisado
        foreach (var lint in ServerCatalog.Lints.Where(l => l.IsConfig(view.FilePath)).ToList()) Reconnect(lint);
        ReloadSuppressions();
    }

    /// <summary>"clangd: pronto", para a barra de status; Problem = parou ou o comando esta errado.</summary>
    public (string Text, bool Problem) StatusOf(CodeView? view)
    {
        if (view == null) return ("", false);
        var (text, problem) = MainStatus(view);
        if (ServerCatalog.LintOf(view.FilePath, view.Language, _folder) is not { } lint || !_clients.TryGetValue(lint.Key, out var client)) return (text, problem);
        return ((text.Length > 0 ? text + " · " : "") + $"{client.Name}: {client.StateText}", problem || client.State == ServerState.Stopped);
    }

    private (string Text, bool Problem) MainStatus(CodeView view)
    {
        if (ServerCatalog.For(view.FilePath, view.Language) is not { } server) return ("", false);
        if (_clients.TryGetValue(server.Key, out var client)) return ($"{client.Name}: {client.StateText}", client.State == ServerState.Stopped);
        var choice = Theme.ServerChoiceOf(server.Key);
        if (choice is { Off: true }) return ("language server desligado", false);
        if (!Loading.IsCompleted) return ("", false);
        if (choice is { Command.Length: > 0 } && ServerCatalog.Parse(choice.Command, "") == null) return ("comando do language server não encontrado", true);
        if (_trusted == false) return ("language servers desligados nesta pasta", false);
        return server.Program.Length > 0 && ServerCatalog.Find(server, choice, Downloads) == null ? ($"{server.Program}: não instalado", false) : ("", false);
    }

    private void End(LanguageClient client)
    {
        client.Dispose();
        _ending.RemoveAll(t => t.IsCompleted);
        _ending.Add(client.Ended);
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        foreach (var d in _documents.ToList()) d.Dispose();
        foreach (var c in _clients.Values) End(c);
        _clients.Clear();
        _diagnostics.Clear();
    }

    /// <summary>Fechando o asmdbg: espera os processos sairem (cada um tem 2 s antes de ser encerrado a forca).</summary>
    public void DisposeAndWait()
    {
        Dispose();
        Task.WaitAll([.. _ending], 4000);
    }
}
