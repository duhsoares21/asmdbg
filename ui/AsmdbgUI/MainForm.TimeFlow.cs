using System.Diagnostics;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>TimeFlow no asmdbg: "◉ Gravar" (F6) executa o programa DOS gravando (o emulador grava cada
/// instrucao, as escritas na memoria e a tela) e, quando ele termina ou o usuario para, salva a gravacao num
/// .tflow e abre o TimeFlow.exe com ela. "⧗ TimeFlow" reabre a ultima gravacao da sessao.</summary>
public sealed partial class MainForm
{
    /// <summary>Tamanho do anel da gravacao (MB): o mais antigo e descartado quando enche.</summary>
    public const int FlowRingMb = 64;
    /// <summary>Gravacoes temporarias guardadas (as mais novas); "Salvar…" no TimeFlow guarda de vez.</summary>
    public const int KeptRecordings = 5;

    public const string RecordTip = "Gravar com o TimeFlow (F6): executa o programa DOS gravando cada instrução, as escritas na memória e a tela; "
        + "ao terminar (ou F6 de novo / Parar) abre a gravação no TimeFlow. Breakpoints param a gravação no ponto; F5 continua.";
    public const string RecordDosOnly = "O TimeFlow grava por enquanto só programas DOS (.COM/.EXE no emulador do asmdbg).";

    private bool _flowRecording, _flowStopAsked, _flowFinishing;
    private string? _lastRecording;

    /// <summary>Pasta das gravacoes temporarias (%LOCALAPPDATA%\asmdbg\timeflow).</summary>
    internal static string RecordingsFolder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "asmdbg", "timeflow");

    internal static string NewRecordingPath(string folder, string program, DateTime now) =>
        Path.Combine(folder, $"{Path.GetFileNameWithoutExtension(program)}-{now:yyyyMMdd-HHmmss}.tflow");

    /// <summary>Apaga as gravacoes temporarias mais antigas, deixando as `keep` mais novas.</summary>
    internal static void PruneRecordings(string folder, int keep)
    {
        if (!Directory.Exists(folder)) return;
        foreach (var old in new DirectoryInfo(folder).GetFiles("*.tflow").OrderByDescending(f => f.LastWriteTimeUtc).Skip(keep))
        {
            try { old.Delete(); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
    }

    /// <summary>TimeFlow.exe: ASMDBG_TIMEFLOW, ao lado do AsmdbgUI.exe (instalado) ou, no clone do repositorio, o
    /// build de ui/TimeFlow acima da pasta do exe (Release, depois Debug).</summary>
    internal static string? FindTimeFlow(string? baseDir = null)
    {
        var env = Environment.GetEnvironmentVariable("ASMDBG_TIMEFLOW");
        if (!string.IsNullOrEmpty(env) && File.Exists(env)) return env;
        baseDir ??= AppContext.BaseDirectory;
        var beside = Path.Combine(baseDir, "TimeFlow.exe");
        if (File.Exists(beside)) return beside;
        for (var dir = new DirectoryInfo(baseDir); dir != null; dir = dir.Parent)
            foreach (var config in new[] { "Release", "Debug" })
            {
                var candidate = Path.Combine(dir.FullName, "ui", "TimeFlow", "bin", config, "net10.0-windows", "TimeFlow.exe");
                if (File.Exists(candidate)) return candidate;
            }
        return null;
    }

    /// <summary>F6: grava (DOS) ou, gravando, para e abre no TimeFlow.</summary>
    private async Task RecordFlow()
    {
        if (_backend == null) return;
        if (_flowRecording) { await StopFlowRecording(); return; }
        if (_busy) return;
        if (!IsComProject)
        {
            SetState(RecordDosOnly);
            _toast.Show("TIMEFLOW: POR ENQUANTO SÓ PROGRAMAS DOS", 2400);
            return;
        }
        await StopSessionForBuild();
        if (!await BuildComAsync(clean: false)) return;
        ShowDosScreen();
        await ApplyDosSpeed();
        var start = await _backend.Call("start") as JsonObject;
        if (start?["exited"]?.GetValue<bool>() == true) { HandleStop(start); return; }
        await _backend.Call("flow_start", new { ring_mb = FlowRingMb });
        _flowRecording = true;
        Log($"[TimeFlow] gravando {Path.GetFileName(_program)} (anel de {FlowRingMb} MB; F6 ou Parar encerra e abre no TimeFlow)");
        _toast.Show("◉ GRAVANDO COM O TIMEFLOW");
        await Exec("cont");
    }

    /// <summary>Para a gravacao: com o programa rodando, pausa (a gravacao termina quando ele para); parado,
    /// termina ja.</summary>
    private async Task StopFlowRecording()
    {
        if (_backend == null || !_flowRecording) return;
        if (_busy)
        {
            _flowStopAsked = true;
            await _backend.Call("interrupt");
            return;
        }
        await FinishFlowRecording();
    }

    /// <summary>Depois de cada execucao (Exec): se a gravacao acabou (programa terminou ou o usuario pediu), salva
    /// e abre; se parou num breakpoint, continua gravando ate o proximo F5 terminar.</summary>
    private async Task AfterRunForFlow()
    {
        if (!_flowRecording || _flowFinishing) return;
        if (!_stopped || _flowStopAsked) { await FinishFlowRecording(); return; }
        SetState("TimeFlow gravando · parado (F5 continua; F6 encerra e abre no TimeFlow)");
        UpdateButtons();
    }

    private async Task FinishFlowRecording()
    {
        if (_backend == null) return;
        _flowFinishing = true;
        try
        {
            try { await _backend.Call("flow_stop"); }
            catch (BackendException) { /* o programa ja terminou: a gravacao acabou com ele */ }
            string folder = RecordingsFolder;
            Directory.CreateDirectory(folder);
            string path = NewRecordingPath(folder, _program ?? "programa", DateTime.Now);
            var saved = await _backend.Call("flow_save", new { path }) as JsonObject;
            _lastRecording = saved?["path"]?.GetValue<string>() ?? path;
            PruneRecordings(folder, KeptRecordings);
            long bytes = saved?["bytes"]?.GetValue<long>() ?? 0;
            Log($"[TimeFlow] gravação salva: {_lastRecording} ({bytes / 1024} KB)");
            if (_stopped) await Exec("kill");
            LaunchTimeFlow(_lastRecording);
        }
        finally
        {
            _flowRecording = _flowStopAsked = _flowFinishing = false;
            UpdateButtons();
        }
    }

    private Task OpenTimeFlow()
    {
        LaunchTimeFlow(_lastRecording != null && File.Exists(_lastRecording) ? _lastRecording : null);
        return Task.CompletedTask;
    }

    /// <summary>Abre o TimeFlow.exe (com o arquivo, se houver) usando o mesmo asmdbg.exe deste asmdbg.</summary>
    private void LaunchTimeFlow(string? file)
    {
        var exe = FindTimeFlow();
        if (exe == null)
        {
            SetState("TimeFlow.exe não encontrado ao lado do asmdbg (reinstale o asmdbg)");
            Log("[TimeFlow] TimeFlow.exe não encontrado" + (file != null ? $"; a gravação está em {file}" : ""));
            return;
        }
        var psi = new ProcessStartInfo(exe) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(exe)! };
        if (file != null) psi.ArgumentList.Add(file);
        if (_backend != null) psi.Environment["ASMDBG_CORE"] = _backend.CorePath;
        Process.Start(psi)?.Dispose();
        SetState(file != null ? "gravação aberta no TimeFlow" : "TimeFlow aberto");
        _toast.Show("⧗ TIMEFLOW");
    }
}
