using System.Globalization;
using System.Runtime.InteropServices;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Como gravar um programa x86-64 ao vivo: o executavel compilado para o TimeFlow (build-timeflow/), seus
/// argumentos, o tamanho total do anel e a taxa de captura da janela (0 = sem tela).</summary>
public sealed record LiveStart(string Program, IReadOnlyList<string> Args, int RingMb, int Screen)
{
    /// <summary>"--live PROGRAMA [--ring MB] [--screen 30|60|0] [-- ARGUMENTOS]", ou null se nao e gravacao ao vivo.</summary>
    public static LiveStart? Parse(string[] args)
    {
        if (args.Length < 2 || args[0] != "--live") return null;
        int ring = 256, screen = 30;
        var rest = new List<string>();
        for (int i = 2; i < args.Length; i++)
        {
            if (args[i] == "--") { rest.AddRange(args[(i + 1)..]); break; }
            if (args[i] == "--ring" && i + 1 < args.Length && int.TryParse(args[i + 1], out int r)) { ring = r; i++; }
            else if (args[i] == "--screen" && i + 1 < args.Length && int.TryParse(args[i + 1], out int s)) { screen = s; i++; }
        }
        return new LiveStart(args[1], rest, ring, screen);
    }
}

/// <summary>Gravacao ao vivo (mockup "antes", etapas 3 e 4): o TimeFlow inicia o programa pelo nucleo (flow_x64_start,
/// sem depurador), mostra a tela capturada e o estado; Pausar e revisar (F6) para o programa no topo do frame e abre a
/// revisao da gravacao lida ali; Continuar volta a gravar; Parar encerra o programa e fica com o que foi gravado.</summary>
public sealed partial class TimeFlowForm
{
    public const string LivePauseTip = "Pausar e revisar (F6): o programa espera no topo do próximo frame e a gravação até ali abre para revisão (fluxo, código, estado); F6 de novo continua gravando";
    public const string LiveStopTip = "Parar: encerra o programa e abre tudo o que foi gravado (Salvar… guarda num .tflow)";
    private const int MarkHotkeyId = 0x7F11;
    private const int PollMs = 100;

    private readonly LiveStart? _liveStart;
    private readonly LivePanel _live = new();
    private readonly TfButton _livePause = new("❚❚", "Pausar e revisar", "F6", LivePauseTip, Theme.Warn);
    private readonly TfButton _liveStop = new("■", "Parar", "", LiveStopTip, Theme.Err);
    private readonly System.Windows.Forms.Timer _liveTimer = new() { Interval = PollMs };
    private readonly List<string> _liveMarks = [];
    private long _liveFrame = -1;
    private bool _livePolling, _liveEnded, _hotkey;
    private JsonObject? _liveStatus;

    public LivePanel LiveView => _live;
    public bool IsLive => _live.Visible;
    public bool LiveEnded => _liveEnded;
    public JsonObject? LiveStatus => _liveStatus;
    public bool LivePolling => _livePolling;
    public bool LiveTimerOn => _liveTimer.Enabled;

    private static void ShowButton(TfButton b, bool on)
    {
        b.Visible = on;
        b.Tag = on ? null : "hidden";
    }

    private static string MachineText(FlowRecording rec) =>
        rec.Machine == "dos" ? "histórico do emulador" : rec.IsX64 ? "x86-64 · build-timeflow" : rec.Machine;

    /// <summary>Inicia o programa gravando e mostra a janela ao vivo.</summary>
    public async Task StartLive(LiveStart start)
    {
        _backend ??= new Backend();
        var st = await _backend.Call("flow_x64_start", new { program = start.Program, args = start.Args, ring_mb = start.RingMb, screen = start.Screen }) as JsonObject
                 ?? throw new InvalidOperationException("flow_x64_start sem resposta");
        Text = $"TimeFlow · {Path.GetFileName(start.Program)} (gravando)";
        _top.PillText = "GRAVANDO";
        _top.PillSub = st["screen"]?.GetValue<int>() is int s and > 0 ? $"tela {s}/s" : "sem tela";
        _top.HasRecording = true;
        _top.CardTitle = Path.GetFileName(start.Program);
        _top.CardSub = "gravando desde o início · sem depurador";
        _top.PosBig = "";
        _top.PosSmall = "";
        RegisterMarkHotkey();
        EnterLive();
    }

    private void EnterLive()
    {
        StopPlay();
        LeaveCompare();
        _rec = null;
        _live.Visible = true;
        _live.BringToFront();
        ShowButton(_livePause, true);
        ShowButton(_liveStop, true);
        foreach (var b in new[] { _open, _save, _compareBtn }) ShowButton(b, false);
        _livePause.SetLabel("❚❚", "Pausar e revisar");
        _livePause.IconColor = Theme.Warn;
        _top.PillText = "GRAVANDO";
        _top.Changed();
        UpdateEnabled();
        _liveTimer.Start();
    }

    private void LeaveLive()
    {
        _liveTimer.Stop();
        _live.Visible = false;
        foreach (var b in new[] { _save, _compareBtn }) ShowButton(b, true);
        UpdateEnabled();
    }

    /// <summary>Uma volta do relogio ao vivo: estado, tempo, anel e a captura mais nova (se veio frame novo).</summary>
    public async Task PollLive()
    {
        if (_backend == null || _livePolling || !_live.Visible) return;
        _livePolling = true;
        try
        {
            var area = _live.ScreenArea;
            var st = await _backend.Call("flow_x64_live", new { after = _liveFrame, max_width = Math.Max(64, area.Width), max_height = Math.Max(64, area.Height) }) as JsonObject;
            if (st == null) return;
            _liveStatus = st;
            if (st["capture"] is JsonObject cap && cap["bgra"]?.GetValue<string>() is { } b64)
            {
                _live.Screen.SetImage(Convert.FromBase64String(b64), cap["shown_width"]!.GetValue<int>(), cap["shown_height"]!.GetValue<int>());
                _liveFrame = cap["capture_frame"]!.GetValue<long>();
            }
            else if (_liveFrame < 0 && st["screen"]?.GetValue<int>() == 0)
                _live.Screen.Clear("sem tela: gravação sem marcador de frame ou com a tela desligada\n(os valores ficam no diário de escritas; a revisão abre ao pausar, ao Parar ou quando o programa termina)");
            else if (_liveFrame < 0 && (st["seconds"]?.GetValue<double>() ?? 0) > 1.5)
                _live.Screen.Clear("programa sem janela própria (console): o TimeFlow mostra os dados — o diário de escritas em volta de cada ponto — na revisão");
            ShowLiveStatus(st);
            if (st["running"]?.GetValue<bool>() == false) await FinishLive("o programa terminou");
        }
        finally { _livePolling = false; }
    }

    private static string Mb(long bytes) => (bytes / 1048576.0).ToString(bytes < 10 << 20 ? "0.0" : "0", CultureInfo.GetCultureInfo("pt-BR")) + " MB";

    private void ShowLiveStatus(JsonObject st)
    {
        var pt = CultureInfo.GetCultureInfo("pt-BR");
        double secs = st["seconds"]?.GetValue<double>() ?? 0;
        long frames = st["frames"]?.GetValue<long>() ?? 0;
        long ring = st["ring"]?.GetValue<long>() ?? 0, used = st["ring_used"]?.GetValue<long>() ?? 0;
        bool wrapped = st["ring_wrapped"]?.GetValue<bool>() == true;
        int rate = st["screen"]?.GetValue<int>() ?? 0;
        long caps = st["captures"]?.GetValue<long>() ?? 0;
        var lines = new List<(string, Color, Font)>
        {
            ($"◉ {TimeSpan.FromSeconds(secs):m\\:ss} gravados", Theme.Err, Theme.Data),
            ($"{frames.ToString("N0", pt)} frames (passagens pelo marcador)", Theme.Ink, Theme.UiSmall),
        };
        if (rate > 0)
        {
            double ms = st["capture_ms"]?.GetValue<double>() ?? 0;
            lines.Add(($"tela {rate}/s · {caps.ToString("N0", pt)} capturas guardadas ({Mb(st["screen_used"]?.GetValue<long>() ?? 0)} de {Mb(st["screen_budget"]?.GetValue<long>() ?? 0)})", Theme.Mut, Theme.UiSmall));
            lines.Add(($"{(st["captures_skipped"]?.GetValue<long>() ?? 0).ToString("N0", pt)} sem frame novo (descartadas) · {ms.ToString("0.0", pt)} ms por captura", Theme.Dim, Theme.UiTiny));
            if (_liveFrame >= 0) lines.Add(($"última captura: frame {_liveFrame.ToString("N0", pt)}", Theme.Dim, Theme.UiTiny));
        }
        else lines.Add(("sem tela", Theme.Mut, Theme.UiSmall));
        if (st["paused"]?.GetValue<bool>() == true) lines.Add(("pausado no marcador de frame", Theme.Warn, Theme.UiSmall));
        string ringText = wrapped
            ? $"{Mb(ring)} cheios: o mais antigo é descartado (gravação contínua; guarda os últimos instantes)"
            : $"{Mb(used)} de {Mb(ring)} usados";
        _live.SetStatus(lines, ring > 0 ? (double)used / ring : 0, ringText);
        _top.PosBig = $"FRAME {frames.ToString("N0", pt)}";
        _top.PosSmall = $"{TimeSpan.FromSeconds(secs):m\\:ss} · ao vivo";
        _top.Changed();
    }

    /// <summary>F6: ao vivo pausa e abre a revisao; na revisao de uma pausa, continua gravando.</summary>
    public async Task ToggleLivePause()
    {
        if (_backend == null || _liveStart == null || _liveEnded) return;
        if (_live.Visible)
        {
            _liveTimer.Stop();
            _paneTime.Crumb = "pausando no topo do frame…";
            var res = await _backend.Call("flow_x64_pause", new { timeout_ms = 5000 }) as JsonObject;
            bool ended = res?["program"]?["running"]?.GetValue<bool>() == false;
            await Review(ended ? "o programa terminou" : "pausado no topo do frame");
            if (ended) EndedButtons();
            else
            {
                _livePause.SetLabel("▶", "Continuar gravando");
                _livePause.IconColor = Theme.Ok;
                _top.PillText = "PAUSADO";
                _top.Changed();
            }
            return;
        }
        await _backend.Call("flow_x64_resume");
        EnterLive();
    }

    /// <summary>Parar: encerra o programa e abre a revisao (o nucleo le a gravacao no marcador, se ele chegar la logo;
    /// senao, onde a thread principal estava).</summary>
    public async Task StopLive()
    {
        if (_backend == null || _liveStart == null || _liveEnded) return;
        await FinishLive("programa encerrado");
    }

    private async Task FinishLive(string why)
    {
        if (_backend == null || _liveEnded) return;
        _liveTimer.Stop();
        try { await _backend.Call("flow_x64_stop"); }
        catch (BackendException) { }
        await Review(why);
        EndedButtons();
    }

    private void EndedButtons()
    {
        _liveEnded = true;
        ShowButton(_livePause, false);
        ShowButton(_liveStop, false);
        UnregisterMarkHotkey();
        ShowButton(_open, true);
        _top.PillText = "GRAVAÇÃO";
        _top.Changed();
    }

    /// <summary>Abre a revisao da gravacao que o nucleo leu (na pausa ou no fim do programa).</summary>
    private async Task Review(string why)
    {
        LeaveLive();
        _rec = await FlowRecording.FromLive(_backend!);
        await ShowRecording();
        if (_liveStart != null) Text = $"TimeFlow · {Path.GetFileName(_liveStart.Program)} · {why}";
        _paneTime.Crumb = $"{why} · {_paneTime.Crumb}";
    }

    /// <summary>⚑ ao vivo: marca o frame que esta rodando (vira o tick da passagem dele ao pausar).</summary>
    public async Task MarkLive()
    {
        if (_backend == null || !_live.Visible) return;
        var res = await _backend.Call("flow_x64_mark", new { label = "" }) as JsonObject;
        long frame = res?["frame"]?.GetValue<long>() ?? 0;
        _liveMarks.Add($"frame {frame.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}");
        _live.SetMarks([.. _liveMarks]);
    }

    // ───────────── atalho global Ctrl+Alt+M (com o programa em foco) ─────────────

    [DllImport("user32.dll")] private static extern bool RegisterHotKey(IntPtr hWnd, int id, uint modifiers, uint vk);
    [DllImport("user32.dll")] private static extern bool UnregisterHotKey(IntPtr hWnd, int id);

    private void RegisterMarkHotkey()
    {
        if (_hotkey || !IsHandleCreated) return;
        const uint ModAlt = 0x1, ModControl = 0x2, ModNoRepeat = 0x4000;
        _hotkey = RegisterHotKey(Handle, MarkHotkeyId, ModAlt | ModControl | ModNoRepeat, (uint)Keys.M);
    }

    private void UnregisterMarkHotkey()
    {
        if (!_hotkey) return;
        UnregisterHotKey(Handle, MarkHotkeyId);
        _hotkey = false;
    }

    protected override void WndProc(ref Message m)
    {
        const int WmHotkey = 0x0312;
        if (m.Msg == WmHotkey && m.WParam == MarkHotkeyId) { _ = Guard(MarkLive); return; }
        base.WndProc(ref m);
    }

    // ───────────── a tela de uma gravacao x86-64 ─────────────

    /// <summary>Painel da esquerda numa gravacao x86-64: a captura da janela do frame do cursor (com a defasagem) ou,
    /// sem capturas (console), o painel de dados com as escritas em volta do cursor. Comparando A × B: as capturas de A
    /// e de B lado a lado; o painel de dados mostra o lado ativo.</summary>
    private async Task ShowX64Screen(long tick)
    {
        if (_rec == null) return;
        _screen.Visible = false;
        var pt = CultureInfo.GetCultureInfo("pt-BR");
        if (_rec.Captures > 0)
        {
            _data.Visible = false;
            _capture.Visible = true;
            var (frame, of, lag, has) = await ApplyCapture(_capture, InPass ? TickA : tick);
            _shotA = (frame, of, lag, has);
            if (InPass)
            {
                var (frameB, ofB, lagB, hasB) = await ApplyCapture(_captureB, TickB);
                _shotB = (frameB, ofB, lagB, hasB);
                _paneScreen.Chip = "A e B · janela";
                _screenCaption.Text = $"A (esquerda) no frame {frame.ToString("N0", pt)} e B (direita) no frame {frameB.ToString("N0", pt)}, no mesmo ponto do fluxo" +
                    (has && hasB ? $" · capturas dos frames {of.ToString("N0", pt)} e {ofB.ToString("N0", pt)}" : " · um dos lados ainda não tem captura");
                return;
            }
            if (has)
            {
                _paneScreen.Chip = $"janela · frame {of.ToString("N0", pt)}";
                _screenCaption.Text = lag > 0
                    ? $"frame {frame.ToString("N0", pt)}: a captura mais próxima é do frame {of.ToString("N0", pt)}, ou de um vizinho (−{lag}); o programa roda mais rápido que a taxa de captura"
                    : $"frame {frame.ToString("N0", pt)}: captura da janela feita de fora do processo (a imagem pode ser de um frame vizinho)";
            }
            else
            {
                _paneScreen.Chip = "janela";
                _screenCaption.Text = $"frame {frame.ToString("N0", pt)}: nenhuma captura até aqui (a primeira veio depois)";
            }
            return;
        }
        _capture.Visible = _captureB.Visible = false;
        _data.Visible = true;
        var (before, after) = await _rec.WritesAround(tick, 9);
        var rows = before.Select(w => (w, _rec.NameOf(w.Addr), false)).Concat(after.Select(w => (w, _rec.NameOf(w.Addr), true))).ToList();
        _data.SetRows(rows, "nenhuma escrita do código do projeto perto deste ponto");
        _paneScreen.Chip = InPass ? $"dados de {char.ToUpperInvariant(_side)} · diário de escritas" : "dados · diário de escritas";
        _screenCaption.Text = InPass
            ? $"console (sem janela): escritas do projeto em volta deste ponto de {char.ToUpperInvariant(_side)}"
            : "programa de console (sem janela): as escritas do código do projeto logo antes e logo depois deste ponto · clique leva à escrita";
    }

    /// <summary>Mostra em `view` a captura do frame de `tick`: (frame do tick, frame da captura, defasagem, achou).</summary>
    private async Task<(long Frame, long Of, long Lag, bool Has)> ApplyCapture(CaptureView view, long tick)
    {
        var area = view.ImageArea;
        var res = await _rec!.Capture(tick, Math.Max(64, area.Width), Math.Max(64, area.Height));
        long frame = res?["frame"]?.GetValue<long>() ?? 0;
        if (res?["kind"]?.GetValue<string>() == "capture" && res["bgra"]?.GetValue<string>() is { } b64)
        {
            view.SetImage(Convert.FromBase64String(b64), res["shown_width"]!.GetValue<int>(), res["shown_height"]!.GetValue<int>());
            long lag = res["lag"]?.GetValue<long>() ?? 0;
            view.Badge = lag > 0 ? $"(−{lag})" : "";
            return (frame, res["capture_frame"]!.GetValue<long>(), lag, true);
        }
        view.Clear("sem imagem: nenhuma captura até este frame");
        return (frame, 0, 0, false);
    }
}
