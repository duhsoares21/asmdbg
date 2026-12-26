using System.Diagnostics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Processo do servidor ('asmdbg serve', o nucleo em C): pedidos JSON por linha, respostas e
/// eventos. Desde a C8c nao ha mais Python: o mesmo asmdbg.exe roda os outros comandos (tools, docs build).</summary>
public sealed class Backend : IDisposable
{
    private readonly Process _proc;
    private readonly Dictionary<int, TaskCompletionSource<JsonNode?>> _pending = new();
    private readonly object _lock = new();
    private int _nextId;

    /// <summary>Eventos assincronos (stopped, output, library, running, log). Chamado fora da thread da UI.</summary>
    public event Action<JsonObject>? EventReceived;
    public event Action<string>? Log;

    /// <summary>O asmdbg.exe em uso.</summary>
    public string CorePath { get; }

    /// <summary>Versao do nucleo, do evento "hello" que abre a conversa (null enquanto nao chega).</summary>
    public string? CoreVersion { get; private set; }

    public Backend()
    {
        CorePath = FindCore() ?? throw new InvalidOperationException(
            "asmdbg.exe nao encontrado ao lado do AsmdbgUI.exe (reinstale o asmdbg)");
        var psi = new ProcessStartInfo(CorePath, "serve")
        {
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = Path.GetDirectoryName(CorePath)!,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
            StandardInputEncoding = new UTF8Encoding(false),
        };
        _proc = Process.Start(psi) ?? throw new InvalidOperationException("nao consegui iniciar o servidor do asmdbg");
        _proc.OutputDataReceived += (_, e) => { if (e.Data != null) OnLine(e.Data); };
        _proc.ErrorDataReceived += (_, e) => { if (!string.IsNullOrEmpty(e.Data)) Log?.Invoke(e.Data); };
        _proc.BeginOutputReadLine();
        _proc.BeginErrorReadLine();
    }

    /// <summary>Outro comando do asmdbg (ex.: "tools build", "docs build"), com a saida redirecionada.</summary>
    public ProcessStartInfo AsmdbgCommand(string args) =>
        new(CorePath, args)
        {
            RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true,
            WorkingDirectory = Path.GetDirectoryName(CorePath)!, StandardOutputEncoding = Encoding.UTF8,
            StandardErrorEncoding = Encoding.UTF8,
        };

    /// <summary>'asmdbg license ...'. Devolve {"ok", "error", "status"}.</summary>
    public Task<JsonObject?> License(params string[] args) => Ask(["license", .. args]);

    /// <summary>'asmdbg update ...'. Devolve {"ok", "error", "status"}; `onLine` recebe o andamento do download, fora da thread da
    /// UI, e cancelar encerra o processo.</summary>
    public Task<JsonObject?> Update(string[] args, Action<string>? onLine = null, CancellationToken cancel = default) =>
        Ask(["update", .. args], onLine, cancel);

    /// <summary>Um processo a parte, porque espera a rede e o servidor pode estar ocupado com o programa em depuracao. A ultima
    /// linha e a resposta em JSON.</summary>
    private async Task<JsonObject?> Ask(string[] args, Action<string>? onLine = null, CancellationToken cancel = default)
    {
        var psi = AsmdbgCommand("");
        foreach (var arg in args.Append("--json")) psi.ArgumentList.Add(arg);
        using var proc = Process.Start(psi) ?? throw new InvalidOperationException("nao consegui iniciar o asmdbg.exe");
        using var stop = cancel.Register(() => { try { proc.Kill(); } catch (InvalidOperationException) { } });
        var errors = proc.StandardError.ReadToEndAsync();
        string last = "";
        while (await proc.StandardOutput.ReadLineAsync().ConfigureAwait(false) is { } line)
        {
            last = line;
            if (!line.StartsWith('{')) onLine?.Invoke(line);
        }
        await proc.WaitForExitAsync().ConfigureAwait(false);
        await errors.ConfigureAwait(false);
        cancel.ThrowIfCancellationRequested();
        return JsonNode.Parse(last) as JsonObject;
    }

    /// <summary>O 'docs build' (baixa com SHA256 fixo, converte e grava o docs.index).</summary>
    public ProcessStartInfo DocsBuildCommand() => AsmdbgCommand("docs build");

    /// <summary>asmdbg.exe: ASMDBG_CORE, ao lado do AsmdbgUI.exe (instalado) ou o build do clone do repositorio
    /// acima da pasta do exe (build/core-release, depois build/core-debug).</summary>
    public static string? FindCore()
    {
        var env = Environment.GetEnvironmentVariable("ASMDBG_CORE");
        if (!string.IsNullOrEmpty(env) && File.Exists(env)) return env;
        var beside = Path.Combine(AppContext.BaseDirectory, "asmdbg.exe");
        if (File.Exists(beside)) return beside;
        for (var dir = new DirectoryInfo(AppContext.BaseDirectory); dir != null; dir = dir.Parent)
            foreach (var build in new[] { "core-release", "core-debug" })
            {
                var candidate = Path.Combine(dir.FullName, "build", build, "asmdbg.exe");
                if (File.Exists(candidate)) return candidate;
            }
        return null;
    }

    private void OnLine(string line)
    {
        JsonObject? obj;
        try { obj = JsonNode.Parse(line) as JsonObject; }
        catch (JsonException) { Log?.Invoke(line); return; }
        if (obj == null) return;
        if (obj["event"]?.GetValue<string>() == "hello") CoreVersion = obj["version"]?.GetValue<string>();
        if (obj["event"] != null) { EventReceived?.Invoke(obj); return; }
        int id = obj["id"]?.GetValue<int>() ?? -1;
        TaskCompletionSource<JsonNode?>? tcs;
        lock (_lock) { _pending.Remove(id, out tcs); }
        if (tcs == null) return;
        if (obj["ok"]?.GetValue<bool>() == true) tcs.SetResult(obj["result"]);
        else tcs.SetException(new BackendException(obj["error"]?.GetValue<string>() ?? "erro", obj["trace"]?.GetValue<string>()));
    }

    public Task<JsonNode?> Call(string cmd, object? args = null)
    {
        int id;
        var tcs = new TaskCompletionSource<JsonNode?>(TaskCreationOptions.RunContinuationsAsynchronously);
        lock (_lock) { id = ++_nextId; _pending[id] = tcs; }
        var req = new JsonObject { ["id"] = id, ["cmd"] = cmd };
        if (args != null) req["args"] = JsonSerializer.SerializeToNode(args);
        lock (_lock)
        {
            _proc.StandardInput.WriteLine(req.ToJsonString());
            _proc.StandardInput.Flush();
        }
        return tcs.Task;
    }

    public void Dispose()
    {
        try
        {
            if (!_proc.HasExited)
            {
                _ = Call("quit");
                if (!_proc.WaitForExit(3000)) _proc.Kill(true);
            }
        }
        catch (Exception) { }
        _proc.Dispose();
    }
}

public sealed class BackendException(string message, string? trace) : Exception(message)
{
    public string? Trace { get; } = trace;
}
