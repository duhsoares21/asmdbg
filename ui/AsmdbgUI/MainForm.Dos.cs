using System.Globalization;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>X3: depuracao de programas DOS .COM no emulador do asmdbg (registradores de 16 bits, pilha
/// SS:SP em words, janela Tela DOS com o teclado do programa).</summary>
public sealed partial class MainForm
{
    private DosScreenForm? _dosScreen;
    private System.Windows.Forms.Timer? _dosTimer;
    private bool _dosPolling, _dosFetching;

    /// <summary>Abre (ou traz para frente) a janela da tela do programa DOS.</summary>
    private void ShowDosScreen()
    {
        if (_dosScreen == null || _dosScreen.IsDisposed)
        {
            _dosScreen = new DosScreenForm(async (text, key) =>
            {
                if (_backend != null) await _backend.Call("dos_key", new { text = text ?? "", key });
            }, async (scan, down, ext) =>
            {
                if (_backend != null) await _backend.Call("dos_keyevent", new { scan, down, extended = ext });
            }, async pct =>
            {
                if (_backend != null) await _backend.Call("dos_speed", new { speed = pct == 0 ? (int?)null : pct });
            });
            _dosScreen.Show(this);
            _ = LoadDosFont();
        }
        else
        {
            if (_dosScreen.WindowState == FormWindowState.Minimized) _dosScreen.WindowState = FormWindowState.Normal;
            if (!_dosScreen.Visible) _dosScreen.Show(this);
            _dosScreen.Activate();
        }
        _dosScreen.SetProgram(_program != null ? Path.GetFileName(_program) : "", "");
    }

    /// <summary>X6: fonte 8x16 da pagina 437 lida pelo servidor (fontes OEM do Windows) para a Tela DOS.</summary>
    private async Task LoadDosFont()
    {
        if (_backend == null || _dosScreen == null) return;
        try
        {
            if (await _backend.Call("dos_font", new { }) is JsonObject res && res["font"]?.GetValue<string>() is { } b64)
                _dosScreen.View.SetFont(Convert.FromBase64String(b64));
        }
        catch (BackendException) { /* sem a fonte: fica a de tela */ }
    }

    /// <summary>Velocidade salva vai para o servidor antes de cada execucao de .COM.</summary>
    private async Task ApplyDosSpeed()
    {
        if (_backend == null) return;
        int pct = Theme.DosSpeed;
        try { await _backend.Call("dos_speed", new { speed = pct == 0 ? (int?)null : pct }); }
        catch (BackendException) { }
    }

    private void StartDosPolling()
    {
        _dosPolling = true;
        if (_dosTimer == null)
        {
            _dosTimer = new System.Windows.Forms.Timer { Interval = 50 };
            _dosTimer.Tick += async (_, _) => { if (_dosPolling) await RefreshDosScreen(); };
        }
        _dosTimer.Start();
    }

    private void StopDosPolling()
    {
        _dosPolling = false;
        _dosTimer?.Stop();
    }

    /// <summary>Le a tela do emulador (dos_screen). final: ultima leitura desta execucao (para o polling).</summary>
    private async Task RefreshDosScreen(bool final = false)
    {
        if (final) StopDosPolling();
        if (_backend == null || _dosScreen == null || _dosScreen.IsDisposed || _dosFetching) return;
        _dosFetching = true;
        try
        {
            if (await _backend.Call("dos_screen", new { pixels = true }) is JsonObject res) _dosScreen.Apply(res);
        }
        catch (BackendException)
        {
            StopDosPolling();      // nenhum programa DOS (encerrado)
        }
        finally { _dosFetching = false; }
    }

    /// <summary>Fim do "Executar sem depurar" de um .COM: codigo de saida ou a falta com a explicacao.</summary>
    private void OnDosProgramExited(JsonObject ev)
    {
        string msg;
        if (ev["code"] is JsonNode c)
        {
            int code = c.GetValue<int>();
            msg = $"terminou com código {code}";
        }
        else
        {
            string why = ev["message"]?.GetValue<string>() ?? ev["reason"]?.GetValue<string>() ?? "?";
            msg = ev["signal"]?.GetValue<string>() == "SIGINT" ? "interrompido" : "parou: " + why;
            if (ev["explanation"]?.GetValue<string>() is { } ex)
            {
                ShowExplanation(ex);
                _bottomTabs.Select(_tabExplain);
                _tabExplain.Text = "Explicação do crash ●";
                _bottomTabs.Refresh(_tabExplain);
                _toast.Show("CRASH DETECTADO · VER EXPLICAÇÃO", 2200);
            }
        }
        Log("[programa] " + msg);
        SetState(msg);
        _dosScreen?.SetState(msg);
        _dosScreen?.SetSpeaker(0);
        _ = RefreshDosScreen(final: true);
    }

    /// <summary>"CS:offset" quando o endereco linear cai no segmento de codigo; senao o linear em hex.</summary>
    public static string SegOff(long linear, long cs)
    {
        long off = linear - cs * 16;
        return off is >= 0 and < 0x10000 ? $"{cs:X4}:{off:X4}" : $"{linear:X5}h";
    }

    /// <summary>Estado de um .COM parado: registradores de 16 bits, pilha SS:SP em words, CS:IP.</summary>
    private async Task ShowDosState(JsonObject st, bool hit)
    {
        var vals = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        foreach (var r in st["registers"]?.AsArray() ?? []) vals[r!["name"]!.GetValue<string>()] = ToLong(r["value"]);
        long V(string n) => vals.GetValueOrDefault(n);
        // registradores de 16 bits: dos de 32 quando o painel esta no modo 386
        long V16(string n) => vals.TryGetValue(n, out var x) ? x : vals.GetValueOrDefault("e" + n) & 0xFFFF;
        long cs = V("cs"), ss = V("ss"), sp = V16("sp");
        long Wide(string n) => vals.TryGetValue("e" + n, out var x) ? x : V(n);
        string loc0 = st["location"] is JsonObject l0 && l0["file"] != null ? $"{Path.GetFileName(l0["file"]!.GetValue<string>())}:{l0["line"]}" : "";
        var regs = new List<RegisterView.Reg>();
        foreach (var r in st["registers"]?.AsArray() ?? [])
        {
            string name = r!["name"]!.GetValue<string>();
            long v = ToLong(r["value"]);
            string extra = name switch
            {
                "ip" => loc0,                                   // CS:IP fica na pilha de chamadas e no status
                "flags" => Flags(v),
                "cs" or "ds" or "es" or "ss" or "fs" or "gs" => $"{v * 16:X5}h",  // base linear do segmento
                _ => v.ToString(CultureInfo.InvariantCulture),
            };
            // X8: com o 386 em uso o servidor manda EAX..ESP (8 digitos) e FS/GS
            int digits = name.Length == 3 && name[0] == 'e' ? 8 : 4;
            regs.Add(new RegisterView.Reg(name, v, extra, r["changed"]?.GetValue<bool>() == true, digits));
        }
        long flags = V("flags");
        _registers.SetState(regs, [], flags, _prevEflags, null, false);
        _prevEflags = flags;
        // editor: o CodeView resolve ax/al/ah... pelas familias rax...; no 8086 sao os proprios 16 bits
        var gp = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase)
        {
            ["rax"] = Wide("ax"), ["rbx"] = Wide("bx"), ["rcx"] = Wide("cx"), ["rdx"] = Wide("dx"),
            ["rsi"] = Wide("si"), ["rdi"] = Wide("di"), ["rbp"] = Wide("bp"), ["rsp"] = sp, ["rip"] = V("ip"),
        };
        _lastGp = gp;
        _lastXmm = null;
        foreach (var ed in _editors.Values) ed.View.SetRegisterValues(gp, null);
        _statusView.Set(rsp: $"SS:SP {ss:X4}:{sp:X4}", rspBad: false);
        _paneStack.Title = "Pilha · SP";
        _paneStack.Note = $"{ss:X4}:{sp:X4}";
        _tower.SpName = "sp";
        var frames = new List<GridRow>();
        foreach (var f in st["frames"]?.AsArray() ?? [])
        {
            var row = new GridRow(f!["level"]!.ToString(), f["func"]?.GetValue<string>() ?? "??", f["where"]?.GetValue<string>() ?? "", SegOff(ToLong(f["addr"]), cs))
            {
                CellFore = [null, null, Theme.Mut, Theme.Dim],
                Current = frames.Count == 0,
            };
            if (f["file"] != null && f["line"] != null) row.Tag = (f["file"]!.GetValue<string>(), f["line"]!.GetValue<int>());
            frames.Add(row);
        }
        _frames.SetRows(frames);
        var dis = new List<GridRow>();
        foreach (var d in st["disassembly"]?.AsArray() ?? [])
        {
            bool cur = d!["current"]?.GetValue<bool>() == true;
            dis.Add(new GridRow(cur ? "▶" : "", SegOff(ToLong(d["addr"]), cs), d["text"]!.GetValue<string>(), d["src"]?.GetValue<string>() ?? "")
            { Current = cur, CellFore = [Theme.Acc, Theme.Mut, null, Theme.Dim] });
        }
        _disasm.SetRows(dis);
        int curIdx = dis.FindIndex(r => r.Current);
        if (curIdx >= 0) _disasm.EnsureVisible(Math.Min(dis.Count - 1, curIdx + 4));
        var stack = new List<GridRow>();
        var cells = new List<StackTower.Cell>();
        long spLin = ss * 16 + sp;
        foreach (var q in st["stack"]?.AsArray() ?? [])
        {
            long a = ToLong(q!["addr"]), v = ToLong(q["value"]);
            string note = q["note"]?.GetValue<string>() ?? "";
            long off = a - spLin;
            stack.Add(new GridRow(q["seg_off"]?.GetValue<string>() ?? $"{a:X5}h", "0x" + v.ToString("x4", CultureInfo.InvariantCulture), $"+{off}", "", "", note)
            {
                Current = off == 0,
                CellFore = [Theme.Mut, null, null, Theme.Ok, null, note.StartsWith("retorno", StringComparison.Ordinal) ? Theme.Warn : Theme.Mut],
            });
            cells.Add(new StackTower.Cell(off, v, note, "", false));
        }
        _stack.SetRows(stack);
        _tower.SetCells(cells);
        await ShowLocation(st, hit);
        await RefreshDosDebug();
    }
}
