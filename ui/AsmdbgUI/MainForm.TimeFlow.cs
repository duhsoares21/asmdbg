using System.Diagnostics;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>TimeFlow no asmdbg: "◉ Gravar" (F6) executa o programa DOS gravando (o emulador grava cada
/// instrucao, as escritas na memoria e a tela) e, quando ele termina ou o usuario para, salva a gravacao num
/// .tflow e abre o TimeFlow.exe com ela. Num projeto x86-64 (CMake) compila a variante gravando em
/// build-timeflow/ e abre o TimeFlow.exe ao vivo com ela (FX3b). "⧗ TimeFlow" reabre a ultima gravacao.</summary>
public sealed partial class MainForm
{
    /// <summary>Tamanho do anel da gravacao (MB): o mais antigo e descartado quando enche.</summary>
    public const int FlowRingMb = 64;
    /// <summary>Gravacoes temporarias guardadas (as mais novas); "Salvar…" no TimeFlow guarda de vez.</summary>
    public const int KeptRecordings = 5;

    public const string RecordTip = "Gravar com o TimeFlow (F6). DOS: executa no emulador gravando cada instrução, as escritas e a tela; ao terminar (ou F6 / Parar) abre no TimeFlow. "
        + "x86-64 (CMake): compila uma variante gravando em build-timeflow/ (o build normal fica intacto) e a executa sem depurador, com a janela do TimeFlow ao vivo. ▾ = opções.";
    public const string RecordOptionsTip = "Opções do Gravar (x86-64): marcador de frame, tela 30/60 por s e tamanho do anel, lembradas por projeto";
    public const string RecordDosOnly = "O TimeFlow grava programas DOS e projetos x86-64 com CMake.";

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
        if (IsCMakeProject && _root != null) { await RecordX64(Theme.TimeFlowOptions(_root) == null); return; }
        if (!IsComProject)
        {
            SetState(RecordDosOnly);
            _toast.Show("TIMEFLOW: DOS OU PROJETO X86-64 COM CMAKE", 2400);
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

    // ───────────── x86-64 (FX3b) ─────────────

    /// <summary>Marcador sugerido pela analise do projeto aberto (flow_x64_suggest), ou null.</summary>
    private async Task<(string File, int Line, string Label, string? Shows)?> SuggestFrame()
    {
        if (_backend == null) return null;
        try
        {
            if (await _backend.Call("flow_x64_suggest") is JsonObject s)
                return (s["file"]!.GetValue<string>(), s["line"]!.GetValue<int>(), s["label"]?.GetValue<string>() ?? "", s["shows"]?.GetValue<string>());
        }
        catch (BackendException ex) { Log("[TimeFlow] sem sugestão de marcador: " + ex.Message); }
        return null;
    }

    /// <summary>MB/s que a ultima gravacao deste projeto mediu (flow_x64_rates; padrao sem gravacao).</summary>
    private async Task<TimeFlowRates> ProjectRates()
    {
        if (_backend == null || _root == null) return TimeFlowRates.Default;
        try
        {
            if (await _backend.Call("flow_x64_rates", new { root = _root }) is JsonObject r) return TimeFlowRates.FromJson(r);
        }
        catch (BackendException ex) { Log("[TimeFlow] sem taxas medidas: " + ex.Message); }
        return TimeFlowRates.Default;
    }

    /// <summary>▾: as opcoes do Gravar deste projeto (sem gravar). Devolve as escolhidas, ou null se cancelou.</summary>
    private async Task<TimeFlowRecordOptions?> EditRecordOptions()
    {
        if (_root == null || !IsCMakeProject) { SetState("Opções do Gravar: só para projetos x86-64 com CMake"); return null; }
        var current = Theme.TimeFlowOptions(_root) ?? new TimeFlowRecordOptions();
        var suggested = await SuggestFrame();
        (string, int)? cursor = CurrentView is CodeView v && v.FilePath.Length > 0
            && (v.IsAsm || v.FilePath.EndsWith(".c", StringComparison.OrdinalIgnoreCase)) ? (v.FilePath, v.CaretLine) : null;
        var rates = await ProjectRates();
        using var dlg = new TimeFlowOptionsDialog(current, suggested, cursor, rates);
        if (dlg.ShowDialog(this) != DialogResult.OK) return null;
        Theme.SetTimeFlowOptions(_root, dlg.Options);
        ApplyFrameMarkers();
        return dlg.Options;
    }

    private async Task RecordOptions()
    {
        if (await EditRecordOptions() is { } o && _root != null)
            SetState($"Gravar: {(o.HasFrame ? $"marcador {Path.GetFileName(o.FrameFile)}:{o.FrameLine}" : "sem marcador")} · {(o.Screen > 0 && o.HasFrame ? $"tela {o.Screen}/s" : "sem tela")} · anel {o.RingMb} MB");
    }

    /// <summary>⧗ na margem do editor na linha do marcador de frame escolhido.</summary>
    private void ApplyFrameMarkers()
    {
        var o = _root != null ? Theme.TimeFlowOptions(_root) : null;
        foreach (var (path, ed) in _editors)
        {
            int line = o is { HasFrame: true } && string.Equals(Path.GetFullPath(o.FrameFile!), path, StringComparison.OrdinalIgnoreCase) ? o.FrameLine : 0;
            if (ed.View.FrameMarkerLine != line) { ed.View.FrameMarkerLine = line; ed.View.Invalidate(); }
        }
    }

    /// <summary>F6 num projeto x86-64: compila a variante gravando (asmdbg timeflow build) e abre o TimeFlow.exe ao vivo
    /// com ela; a primeira vez (ou com ▾) mostra as opcoes antes.</summary>
    private async Task RecordX64(bool askFirst)
    {
        if (_backend == null || _root == null) return;
        var o = askFirst ? await EditRecordOptions() : Theme.TimeFlowOptions(_root);
        if (o == null) return;
        string? program = null;
        _busy = true;
        UpdateButtons();
        try
        {
            SaveAllDirty();
            string frame = o.HasFrame ? $" --frame \"{o.FrameFile}:{o.FrameLine}\"" : "";
            Log($"[TimeFlow] compilando a variante gravando em {Path.Combine(_root, "build-timeflow")}" + (o.HasFrame ? $" (marcador {Path.GetFileName(o.FrameFile)}:{o.FrameLine})" : " (sem marcador)"));
            SetState("TimeFlow: compilando a variante gravando (build-timeflow/)…");
            _bottomTabs.Select(_tabOutput);
            int code = await RunAsmdbg($"timeflow build \"{_root}\"{frame}", "[TimeFlow] ", line =>
            {
                if (line.StartsWith("programa: ", StringComparison.Ordinal)) program = line["programa: ".Length..].Trim();
                SetState("TimeFlow: " + Clip(line));
            });
            if (code != 0 || program == null) { SetState($"TimeFlow: a variante gravando não compilou (código {code}; veja a aba Saída)"); _toast.Show("TIMEFLOW: BUILD FALHOU · VER SAÍDA", 2400); return; }
        }
        finally
        {
            _busy = false;
            UpdateButtons();
        }
        var args = new List<string>();
        try
        {
            if (await _backend.Call("run_settings") is JsonObject rs)
                args.AddRange(rs["args"]?.AsArray().Select(a => a?.GetValue<string>() ?? "") ?? []);
        }
        catch (BackendException) { }
        int screen = o.HasFrame ? o.Screen : 0;
        Log($"[TimeFlow] gravando {Path.GetFileName(program)} ao vivo (anel {o.RingMb} MB, {(screen > 0 ? $"tela {screen}/s" : "sem tela")})");
        LaunchTimeFlowLive(program, o.RingMb, screen, args);
    }

    /// <summary>TimeFlow.exe --live: o TimeFlow inicia o programa gravando pelo mesmo asmdbg.exe.</summary>
    private void LaunchTimeFlowLive(string program, int ringMb, int screen, IReadOnlyList<string> args)
    {
        var exe = FindTimeFlow();
        if (exe == null) { SetState("TimeFlow.exe não encontrado ao lado do asmdbg (reinstale o asmdbg)"); return; }
        var psi = new ProcessStartInfo(exe) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(exe)! };
        foreach (var a in new[] { "--live", program, "--ring", ringMb.ToString(System.Globalization.CultureInfo.InvariantCulture), "--screen", screen.ToString(System.Globalization.CultureInfo.InvariantCulture) })
            psi.ArgumentList.Add(a);
        if (args.Count > 0) { psi.ArgumentList.Add("--"); foreach (var a in args) psi.ArgumentList.Add(a); }
        if (_backend != null) psi.Environment["ASMDBG_CORE"] = _backend.CorePath;
        Process.Start(psi)?.Dispose();
        SetState("TimeFlow ao vivo: ❚❚ Pausar e revisar (F6 na janela do TimeFlow) · ⚑ Ctrl+Alt+M marca com o programa em foco");
        _toast.Show("◉ GRAVANDO COM O TIMEFLOW");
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
