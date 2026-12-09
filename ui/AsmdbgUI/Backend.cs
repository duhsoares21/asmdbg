using System.Diagnostics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Processo 'python -m asmdbg serve': pedidos JSON por linha, respostas e eventos.</summary>
public sealed class Backend : IDisposable
{
    private readonly Process _proc;
    private readonly Dictionary<int, TaskCompletionSource<JsonNode?>> _pending = new();
    private readonly object _lock = new();
    private int _nextId;

    /// <summary>Eventos assincronos (stopped, output, library, running, log). Chamado fora da thread da UI.</summary>
    public event Action<JsonObject>? EventReceived;
    public event Action<string>? Log;

    public string PythonPath { get; }
    public string RepoRoot { get; }

    public Backend()
    {
        RepoRoot = FindRepoRoot();
        PythonPath = FindPython(RepoRoot);
        var psi = new ProcessStartInfo(PythonPath, "-m asmdbg serve")
        {
            RedirectStandardInput = true, RedirectStandardOutput = true, RedirectStandardError = true,
            UseShellExecute = false, CreateNoWindow = true, WorkingDirectory = RepoRoot,
            StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
            StandardInputEncoding = new UTF8Encoding(false),
        };
        // Com ASMDBG_PYTHON (lancado por 'asmdbg ui') usa o pacote instalado; senao, o clone do repositorio.
        if (string.IsNullOrEmpty(Environment.GetEnvironmentVariable("ASMDBG_PYTHON")) &&
            File.Exists(Path.Combine(RepoRoot, "asmdbg", "__init__.py")))
            psi.Environment["PYTHONPATH"] = RepoRoot;
        psi.Environment["PYTHONIOENCODING"] = "utf-8";
        _proc = Process.Start(psi) ?? throw new InvalidOperationException("nao consegui iniciar o Python");
        _proc.OutputDataReceived += (_, e) => { if (e.Data != null) OnLine(e.Data); };
        _proc.ErrorDataReceived += (_, e) => { if (!string.IsNullOrEmpty(e.Data)) Log?.Invoke(e.Data); };
        _proc.BeginOutputReadLine();
        _proc.BeginErrorReadLine();
    }

    /// <summary>Outro comando do asmdbg com o mesmo Python e PYTHONPATH do servidor (ex.: "docs build").</summary>
    public ProcessStartInfo AsmdbgCommand(string args)
    {
        var psi = new ProcessStartInfo(PythonPath, "-m asmdbg " + args)
        {
            RedirectStandardOutput = true, RedirectStandardError = true, UseShellExecute = false, CreateNoWindow = true,
            WorkingDirectory = RepoRoot, StandardOutputEncoding = Encoding.UTF8, StandardErrorEncoding = Encoding.UTF8,
        };
        if (string.IsNullOrEmpty(Environment.GetEnvironmentVariable("ASMDBG_PYTHON")) &&
            File.Exists(Path.Combine(RepoRoot, "asmdbg", "__init__.py")))
            psi.Environment["PYTHONPATH"] = RepoRoot;
        psi.Environment["PYTHONIOENCODING"] = "utf-8";
        return psi;
    }

    public static string FindRepoRoot()
    {
        var env = Environment.GetEnvironmentVariable("ASMDBG_ROOT");
        if (!string.IsNullOrEmpty(env) && File.Exists(Path.Combine(env, "asmdbg", "__init__.py"))) return env;
        // instalado (P5): <instalacao>\python\asmdbg ao lado do AsmdbgUI.exe
        var bundled = Path.Combine(AppContext.BaseDirectory, "python");
        if (File.Exists(Path.Combine(bundled, "asmdbg", "__init__.py"))) return bundled;
        var dir = new DirectoryInfo(AppContext.BaseDirectory);
        while (dir != null)
        {
            if (File.Exists(Path.Combine(dir.FullName, "asmdbg", "__init__.py"))) return dir.FullName;
            dir = dir.Parent;
        }
        return Environment.CurrentDirectory;
    }

    private static string FindPython(string root)
    {
        var env = Environment.GetEnvironmentVariable("ASMDBG_PYTHON");
        if (!string.IsNullOrEmpty(env) && File.Exists(env)) return env;
        var bundled = Path.Combine(AppContext.BaseDirectory, "python", "python.exe");
        if (File.Exists(bundled)) return bundled;
        var venv = Path.Combine(root, ".venv", "Scripts", "python.exe");
        if (File.Exists(venv)) return venv;
        return "python";
    }

    private void OnLine(string line)
    {
        JsonObject? obj;
        try { obj = JsonNode.Parse(line) as JsonObject; }
        catch (JsonException) { Log?.Invoke(line); return; }
        if (obj == null) return;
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
