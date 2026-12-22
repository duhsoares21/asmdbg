using System.Globalization;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Janela do TimeFlow com uma gravacao (layout da v3, modo "Gravacao"): tela refeita da gravacao,
/// fluxo em raias, codigo com passagens, estado + ultima escrita e linha do tempo. Anda por bloco, por frame
/// (passagens pelo marcador) e reproduz. Tudo vem do nucleo (flow_*), sem o projeto.</summary>
public sealed class TimeFlowForm : Form
{
    public const int Around = 40;
    public const int MaxVariables = 40;
    public const int ChangeLimit = 2000;

    private Backend? _backend;
    private FlowRecording? _rec;
    private AtInfo? _at;
    private long _cursor;
    private long? _pending;
    private bool _moving;
    private readonly List<SymbolInfo> _pinned = [];
    private readonly string? _startFile;

    private readonly TfButton _open = new("⤒", "Abrir…", "^O", "Abrir uma gravação do TimeFlow (.tflow)");
    private readonly TfButton _save = new("⤓", "Salvar…", "^S", "Salvar esta gravação num arquivo .tflow (abre depois sem o projeto)");
    private readonly TfButton _prevB = new("⏮", "", "←", "Bloco anterior");
    private readonly TfButton _prevF = new("◀", "", "⇧←", "Frame anterior");
    private readonly TfButton _play = new("▶", "Reproduzir", "", "Reproduzir a gravação (espaço): um frame por passo; sem marcador de frame, 1/600 da gravação por passo", Theme.Ok);
    private readonly TfButton _nextF = new("▶", "", "⇧→", "Próximo frame");
    private readonly TfButton _nextB = new("⏭", "", "→", "Próximo bloco");
    private readonly TopStrip _top;
    private readonly FlowPane _paneScreen = new("Tela") { Crumb = "neste ponto", Chip = "tela do emulador" };
    private readonly FlowPane _paneFlow = new("Fluxo");
    private readonly FlowPane _paneCode = new("Código") { Chip = "passagens · A" };
    private readonly FlowPane _paneState = new("Estado") { Crumb = "qualquer endereço", Chip = "+ fixar" };
    private readonly FlowPane _paneTime = new("Linha do tempo") { Crumb = "DOS · histórico do emulador · cada instrução · memória e tela" };
    private readonly DosScreenView _screen = new() { Dock = DockStyle.Fill };
    private readonly Label _screenCaption = new()
    {
        Dock = DockStyle.Bottom, Height = Theme.S(40), ForeColor = Theme.Dim, BackColor = Theme.Panel, Font = Theme.UiTiny,
        Text = "tela do emulador refeita da gravação em cada ponto (memória de vídeo, modo e paleta gravados)",
        Padding = new Padding(Theme.S(8), Theme.S(4), Theme.S(8), 0),
    };
    private readonly FlowLanes _lanes = new() { Dock = DockStyle.Fill };
    private readonly PassCode _code = new() { Dock = DockStyle.Fill };
    private readonly StateView _state = new() { Dock = DockStyle.Fill };
    private readonly TimelineView _time = new() { Dock = DockStyle.Fill };
    private readonly System.Windows.Forms.Timer _playTimer = new() { Interval = 33 };

    public FlowRecording? Recording => _rec;
    public AtInfo? At => _at;
    public long CursorTick => _cursor;
    public bool Playing => _playTimer.Enabled;
    public DosScreenView ScreenView => _screen;
    public StateView StateView => _state;
    public FlowLanes LanesView => _lanes;
    public PassCode CodeView => _code;
    public string PositionText => _top.PosBig + " · " + _top.PosSmall;

    public TimeFlowForm(string? file)
    {
        _startFile = file;
        Text = "TimeFlow";
        BackColor = Theme.Bg;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        KeyPreview = true;
        StartPosition = FormStartPosition.CenterScreen;
        Size = new Size(Theme.S(1600), Theme.S(960));
        MinimumSize = new Size(Theme.S(1100), Theme.S(700));
        try
        {
            using var s = typeof(Theme).Assembly.GetManifestResourceStream("asmdbg.ico");
            if (s != null) Icon = new Icon(s);
        }
        catch (ArgumentException) { }
        _top = new TopStrip([_open, _save], [_prevB, _prevF, _play, _nextF, _nextB]);
        _paneScreen.Controls.Add(_screen);
        _paneScreen.Controls.Add(_screenCaption);
        _paneFlow.Controls.Add(_lanes);
        _paneCode.Controls.Add(_code);
        _paneState.Controls.Add(_state);
        _paneTime.Controls.Add(_time);
        Controls.AddRange([_top, _paneScreen, _paneFlow, _paneCode, _paneState, _paneTime]);

        _open.Click += async (_, _) => await Guard(OpenDialog);
        _save.Click += async (_, _) => await Guard(SaveDialog);
        _prevB.Click += async (_, _) => await Guard(() => Step(-1, frame: false));
        _nextB.Click += async (_, _) => await Guard(() => Step(1, frame: false));
        _prevF.Click += async (_, _) => await Guard(() => Step(-1, frame: true));
        _nextF.Click += async (_, _) => await Guard(() => Step(1, frame: true));
        _play.Click += (_, _) => TogglePlay();
        _playTimer.Tick += async (_, _) => await Guard(PlayTick);
        _time.Seek += t => _ = Guard(() => MoveTo(t));
        _lanes.RunClicked += r => _ = Guard(() => MoveTo(r.Tick));
        _code.LineClicked += line => _ = Guard(() => GoToPass(_code.File, line, forward: true));
        _code.LineMenu += (line, pt) => ShowLineMenu(line, pt);
        _state.SelectionChanged += row => _ = Guard(ShowSelected);
        _state.GoToWrite += () => _ = Guard(GoToLastWrite);
        _paneState.ChipClicked += () => _ = Guard(PinVariable);
        _paneTime.ChipClicked += ShowFrameMenu;
        UpdateEnabled();
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        Theme.DarkTitleBar(this);
    }

    protected override async void OnShown(EventArgs e)
    {
        base.OnShown(e);
        await Guard(async () =>
        {
            if (Backend.FindCore() == null)
                throw new InvalidOperationException("asmdbg.exe não encontrado ao lado do TimeFlow.exe (reinstale o asmdbg)");
            _backend ??= new Backend();
            try
            {
                if (await _backend.Call("dos_font", new { }) is JsonObject f && f["font"]?.GetValue<string>() is { } b64)
                    _screen.SetFont(Convert.FromBase64String(b64));
            }
            catch (BackendException) { }
            if (_startFile != null) await OpenFile(_startFile);
        });
    }

    protected override void OnFormClosed(FormClosedEventArgs e)
    {
        _playTimer.Stop();
        _backend?.Dispose();
        base.OnFormClosed(e);
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_top == null) return;
        int gap = Theme.S(8), w = ClientSize.Width, h = ClientSize.Height;
        _top.SetBounds(gap, gap / 2, w - 2 * gap, Theme.S(54));
        int timeH = Theme.S(170);
        int midTop = _top.Bottom + gap / 2, midBottom = h - gap - timeH - gap;
        _paneTime.SetBounds(gap, h - gap - timeH, w - 2 * gap, timeH);
        double total = 0.92 + 1.3 + 1.0, avail = w - 4 * gap;
        int c1 = (int)(avail * 0.92 / total), c2 = (int)(avail * 1.3 / total), c3 = (int)avail - c1 - c2;
        int mh = Math.Max(Theme.S(200), midBottom - midTop);
        _paneScreen.SetBounds(gap, midTop, c1, mh);
        int flowH = (int)((mh - gap) * 1.05 / 2.05);
        _paneFlow.SetBounds(2 * gap + c1, midTop, c2, flowH);
        _paneCode.SetBounds(2 * gap + c1, midTop + flowH + gap, c2, mh - flowH - gap);
        _paneState.SetBounds(3 * gap + c1 + c2, midTop, c3, mh);
    }

    private async Task Guard(Func<Task> action)
    {
        try { await action(); }
        catch (BackendException ex) { _paneTime.Crumb = "⚠ " + ex.Message; }
        catch (InvalidOperationException ex) { _paneTime.Crumb = "⚠ " + ex.Message; }
    }

    private void UpdateEnabled()
    {
        bool has = _rec != null;
        foreach (var b in new[] { _save, _prevB, _nextB, _play }) b.Enabled = has;
        _prevF.Enabled = _nextF.Enabled = has && _rec!.Frames.Count > 0;
    }

    // ───────────── arquivo ─────────────

    private async Task OpenDialog()
    {
        using var dlg = new OpenFileDialog { Filter = "Gravação do TimeFlow (*.tflow)|*.tflow|Todos os arquivos|*.*", Title = "Abrir gravação" };
        if (dlg.ShowDialog(this) == DialogResult.OK) await OpenFile(dlg.FileName);
    }

    private async Task SaveDialog()
    {
        if (_rec == null) return;
        using var dlg = new SaveFileDialog
        {
            Filter = "Gravação do TimeFlow (*.tflow)|*.tflow", Title = "Salvar gravação", DefaultExt = "tflow",
            FileName = Path.GetFileNameWithoutExtension(_rec.Program) + ".tflow",
        };
        if (dlg.ShowDialog(this) != DialogResult.OK) return;
        await _rec.Save(dlg.FileName);
        _paneTime.Crumb = "salvo em " + dlg.FileName;
    }

    /// <summary>Abre um .tflow (no mesmo nucleo: flow_open troca a gravacao) e vai ao inicio.</summary>
    public async Task OpenFile(string path)
    {
        _backend ??= new Backend();
        StopPlay();
        _rec = await FlowRecording.Open(_backend, path);
        _pinned.Clear();
        Text = $"TimeFlow · {Path.GetFileName(_rec.Program)} · {Path.GetFileName(_rec.FilePathOpened)}";
        _top.HasRecording = true;
        _top.PillText = "GRAVAÇÃO";
        _top.PillSub = _rec.Machine == "dos" ? "histórico do emulador" : _rec.Machine;
        _top.CardTitle = "A · " + Path.GetFileName(_rec.Program);
        long n = _rec.NowTick - _rec.BaseTick;
        _top.CardSub = $"{n.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} instruções · {Path.GetFileName(_rec.FilePathOpened)}";
        _top.Changed();
        _time.SetRange(_rec.BaseTick, _rec.NowTick, _rec.Frames);
        UpdateFrameChip();
        await LoadRows(_rec.DefaultVariables(MaxVariables));
        _cursor = _rec.BaseTick;
        UpdateEnabled();
        await MoveTo(_rec.BaseTick);
        await ShowSelected();
    }

    private async Task LoadRows(IEnumerable<SymbolInfo> vars)
    {
        if (_rec == null) return;
        var rows = new List<StateRow>();
        foreach (var v in vars.Concat(_pinned).DistinctBy(v => (v.Addr, v.Size)))
        {
            var row = new StateRow(v) { InitialHex = await _rec.Value(v, _rec.BaseTick) };
            row.Changes = await _rec.Changes(v, ChangeLimit);
            rows.Add(row);
        }
        _state.SetRows(rows);
    }

    private async Task PinVariable()
    {
        if (_rec == null) return;
        string? text = Prompt("Fixar no Estado", "Símbolo ou endereço (ex.: total, total,4, 0x1234, B800h,2):");
        if (string.IsNullOrWhiteSpace(text)) return;
        var v = _rec.ParseVariable(text);
        if (v == null) { _paneTime.Crumb = $"\"{text}\": símbolo ou endereço inválido"; return; }
        _pinned.Add(v);
        await LoadRows(_state.Rows.Select(r => r.Variable).Where(x => !_pinned.Contains(x)));
        await Show(_cursor);
        int i = _state.Rows.ToList().FindIndex(r => r.Variable == v);
        if (i >= 0) _state.Select(i);
    }

    private string? Prompt(string title, string label)
    {
        using var f = new Form
        {
            Text = title, FormBorderStyle = FormBorderStyle.FixedDialog, StartPosition = FormStartPosition.CenterParent,
            MinimizeBox = false, MaximizeBox = false, BackColor = Theme.Panel, ForeColor = Theme.Ink, Font = Theme.Ui,
            ClientSize = new Size(Theme.S(460), Theme.S(118)),
        };
        var lab = new Label { Text = label, AutoSize = false, Bounds = new Rectangle(Theme.S(12), Theme.S(10), Theme.S(436), Theme.S(22)), ForeColor = Theme.Mut };
        var box = new TextBox { Bounds = new Rectangle(Theme.S(12), Theme.S(38), Theme.S(436), Theme.S(26)) };
        Theme.DarkNative(box);
        var ok = new NeonButton("✓", "Fixar") { Location = new Point(Theme.S(360), Theme.S(76)) };
        ok.Click += (_, _) => { f.DialogResult = DialogResult.OK; f.Close(); };
        f.AcceptButton = null;
        box.KeyDown += (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; f.DialogResult = DialogResult.OK; f.Close(); } };
        f.Controls.AddRange([lab, box, ok]);
        f.HandleCreated += (_, _) => Theme.DarkTitleBar(f);
        return f.ShowDialog(this) == DialogResult.OK ? box.Text : null;
    }

    // ───────────── navegacao ─────────────

    /// <summary>Vai para o tick (pedidos seguidos, como arrastar a linha do tempo, ficam so com o ultimo).</summary>
    public async Task MoveTo(long tick)
    {
        if (_rec == null) return;
        _pending = _rec.Clamp(tick);
        if (_moving) return;
        _moving = true;
        try
        {
            while (_pending is long t)
            {
                _pending = null;
                await Show(t);
            }
        }
        finally { _moving = false; }
    }

    public async Task Step(int dir, bool frame)
    {
        if (_rec == null || _at == null) return;
        long? target = frame
            ? (dir > 0 ? _rec.NextFrame(_cursor) : _rec.PrevFrame(_cursor))
            : (dir > 0 ? _rec.NextBlock(_at) : _rec.PrevBlock(_at));
        if (target is long t) await MoveTo(t);
    }

    private async Task PlayTick()
    {
        if (_rec == null || _moving) return;
        if (_rec.PlayStep(_cursor) is long next) await MoveTo(next);
        else StopPlay();
    }

    public void TogglePlay()
    {
        if (_rec == null) return;
        if (_playTimer.Enabled) { StopPlay(); return; }
        if (_cursor >= _rec.NowTick) _ = MoveTo(_rec.BaseTick);
        _playTimer.Start();
        _play.SetLabel("❚❚", "Pausar");
        _top.Changed();
    }

    private void StopPlay()
    {
        if (!_playTimer.Enabled) return;
        _playTimer.Stop();
        _play.SetLabel("▶", "Reproduzir");
        _top.Changed();
    }

    private async Task GoToPass(string file, int line, bool forward)
    {
        if (_rec == null || file.Length == 0) return;
        var ticks = await _rec.Passes(file, line);
        if (ticks.Count == 0) { _paneTime.Crumb = $"{Path.GetFileName(file)}:{line} não executou nesta gravação"; return; }
        long target = forward ? ticks.FirstOrDefault(t => t > _cursor, ticks[0]) : ticks.LastOrDefault(t => t < _cursor, ticks[^1]);
        await MoveTo(target);
    }

    private async Task GoToLastWrite()
    {
        if (_rec == null || _state.Selected is not StateRow row) return;
        var lw = await _rec.LastWrite(row.Variable, _cursor);
        if (lw?["found"]?.GetValue<bool>() == true) await MoveTo(lw["tick"]!.GetValue<long>());
    }

    protected override bool ProcessCmdKey(ref Message msg, Keys keyData)
    {
        Func<Task>? act = keyData switch
        {
            Keys.Left => () => Step(-1, false),
            Keys.Right => () => Step(1, false),
            Keys.Shift | Keys.Left => () => Step(-1, true),
            Keys.Shift | Keys.Right => () => Step(1, true),
            Keys.Home => () => MoveTo(_rec?.BaseTick ?? 0),
            Keys.End => () => MoveTo(_rec?.NowTick ?? 0),
            Keys.Space => () => { TogglePlay(); return Task.CompletedTask; },
            Keys.Control | Keys.O => OpenDialog,
            Keys.Control | Keys.S => SaveDialog,
            _ => null,
        };
        if (act == null || ActiveControl is TextBox) return base.ProcessCmdKey(ref msg, keyData);
        _ = Guard(act);
        return true;
    }

    // ───────────── marcador de frame ─────────────

    private void UpdateFrameChip()
    {
        if (_rec == null) { _paneTime.Chip = ""; return; }
        string what = "nenhum (só instruções)";
        if (_rec.FrameAddr is long a)
        {
            var loop = _rec.Loops.FirstOrDefault(l => l.Addr == a);
            what = loop != null ? $"{loop.Label} · {loop.Src}" : $"0x{a:X}";
        }
        _paneTime.Chip = $"frame = {what} · {_rec.Frames.Count} frames ▾";
    }

    private void ShowFrameMenu()
    {
        if (_rec == null) return;
        var menu = Theme.MakeMenu();
        foreach (var loop in _rec.Loops.Take(12))
        {
            var item = new ToolStripMenuItem($"{loop.Label} · {loop.Src} · {loop.BackJumps} voltas" + (loop.Addr == _rec.SuggestedFrame ? " (sugerido)" : ""))
            { Checked = loop.Addr == _rec.FrameAddr };
            item.Click += async (_, _) => await Guard(() => SetFrame(loop.Addr));
            menu.Items.Add(item);
        }
        if (_rec.Loops.Count == 0) menu.Items.Add(new ToolStripMenuItem("nenhum laço rodou mais de uma vez") { Enabled = false });
        menu.Items.Add(new ToolStripSeparator());
        var none = new ToolStripMenuItem("nenhum (só instruções)") { Checked = _rec.FrameAddr == null };
        none.Click += async (_, _) => await Guard(() => SetFrame(null));
        menu.Items.Add(none);
        menu.Items.Add(new ToolStripMenuItem("outra linha: botão direito no código") { Enabled = false });
        menu.Show(_paneTime, new Point(_paneTime.ChipBounds.Left, _paneTime.ChipBounds.Bottom));
    }

    public async Task SetFrame(long? addr)
    {
        if (_rec == null) return;
        await _rec.SetFrameMarker(addr);
        AfterFrameChange();
        await Show(_cursor);
    }

    private void AfterFrameChange()
    {
        _time.SetRange(_rec!.BaseTick, _rec.NowTick, _rec.Frames);
        UpdateFrameChip();
        UpdateEnabled();
    }

    private void ShowLineMenu(int line, Point pt)
    {
        if (_rec == null || _code.File.Length == 0) return;
        string file = _code.File;
        var menu = Theme.MakeMenu();
        var next = new ToolStripMenuItem("Próxima passagem por esta linha");
        next.Click += async (_, _) => await Guard(() => GoToPass(file, line, true));
        var prev = new ToolStripMenuItem("Passagem anterior por esta linha");
        prev.Click += async (_, _) => await Guard(() => GoToPass(file, line, false));
        var mark = new ToolStripMenuItem("⧗ Usar como marcador de frame");
        mark.Click += async (_, _) => await Guard(async () =>
        {
            await _rec.SetFrameMarker(file, line);
            AfterFrameChange();
            await Show(_cursor);
        });
        menu.Items.AddRange([next, prev, new ToolStripSeparator(), mark]);
        menu.Show(_code, pt);
    }

    // ───────────── mostrar um ponto ─────────────

    private async Task Show(long tick)
    {
        if (_rec == null) return;
        var at = await _rec.At(tick, Around);
        _at = at;
        _cursor = tick;
        if (await _rec.Screen(tick) is JsonObject scr) ApplyScreen(scr);
        foreach (var row in _state.Rows)
        {
            row.Value = FlowRecording.ValueText(await _rec.Value(row.Variable, tick));
            row.ChangedJustBefore = row.Changes?.Any(c => c.Tick == tick - 1) == true;
        }
        _state.SetTime(_rec.BaseTick, _rec.NowTick, tick);
        await ShowLastWrite();
        _lanes.SetRuns(at.Runs, at.Current);
        await ShowCode(at);
        _time.SetCursor(tick);
        int frame = _rec.FrameNumber(tick);
        string fn = _rec.FrameAddr == null ? "SEM FRAME" : $"FRAME {frame}";
        _paneFlow.Crumb = string.Join(" › ", new[] { _rec.FrameAddr == null ? "" : $"frame {frame}", at.Function, at.Label != at.Function ? AtInfo.ShortLabel(at.Function, at.Label) : "" }.Where(s => s.Length > 0));
        _paneFlow.Chip = at.End ? "fim da gravação" : at.Src;
        _top.PosBig = at.End ? "FIM" : fn;
        string block = at.RunIndex is long ri ? $"bloco {(ri + 1).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}/{_rec.Runs.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} · " : "";
        _top.PosSmall = $"{block}instr. {(tick - _rec.BaseTick).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}/{(_rec.NowTick - _rec.BaseTick).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}";
        _top.Changed();
        _screenCaption.Text = (at.End ? "fim da gravação · " : $"antes de {at.Src} · ") +
            "tela do emulador refeita da gravação (memória de vídeo, modo e paleta gravados)";
    }

    private void ApplyScreen(JsonObject res)
    {
        int mode = res["mode"]?.GetValue<int>() ?? 3;
        var cur = res["cursor"]?.AsArray();
        if (mode == 0x13 && res["pixels"] is { } px)
        {
            var pal = (res["palette"]?.AsArray() ?? []).Select(c => (c![0]!.GetValue<int>(), c[1]!.GetValue<int>(), c[2]!.GetValue<int>())).ToList();
            _screen.SetGraphics(Convert.FromBase64String(px.GetValue<string>()), pal);
        }
        else if (res["cells"] is { } cells)
            _screen.SetText(mode, res["cols"]?.GetValue<int>() ?? 80, res["rows"]?.GetValue<int>() ?? 25,
                Convert.FromBase64String(cells.GetValue<string>()), cur?[0]?.GetValue<int>() ?? 0, cur?[1]?.GetValue<int>() ?? 0);
        _paneScreen.Chip = mode == 0x13 ? "tela do emulador · 13h" : $"tela do emulador · texto {_screen.Columns}×{_screen.Rows}";
    }

    private async Task ShowCode(AtInfo at)
    {
        if (_rec == null) return;
        string? file = at.File ?? at.Run?.File ?? at.Runs.LastOrDefault()?.File;
        if (file != null && !string.Equals(file, _code.File, StringComparison.OrdinalIgnoreCase))
        {
            var hits = _rec.Hits.Where(h => string.Equals(h.Key.File, file, StringComparison.OrdinalIgnoreCase)).ToDictionary(h => h.Key.Line, h => h.Value);
            _code.SetSource(file, await _rec.Source(file), hits);
        }
        int bandFrom = 0, bandTo = 0;
        if (at.Run is RunInfo r && r.Line is int l0)
        {
            bandFrom = l0;
            bandTo = Math.Max(l0, r.LastLine ?? at.Line ?? l0);
        }
        int frameLine = 0;
        if (_rec.FrameAddr is long fa && _rec.Loops.FirstOrDefault(lp => lp.Addr == fa) is { } loop && string.Equals(loop.File, _code.File, StringComparison.OrdinalIgnoreCase))
            frameLine = loop.Line ?? 0;
        _code.SetCurrent(at.End ? 0 : at.Line ?? 0, bandFrom, bandTo, frameLine);
        _paneCode.Crumb = file == null ? "" : Path.GetFileName(file) + " · cópia gravada" + (at.Function.Length > 0 ? " · " + at.Function : "");
    }

    private async Task ShowSelected()
    {
        if (_rec == null) return;
        var row = _state.Selected;
        var events = new List<(long, string)>();
        if (row?.Changes != null)
            foreach (var c in row.Changes) events.Add((c.Tick + 1, $"{row.Variable.Name} → {FlowRecording.ValueText(c.Hex)}"));
        _time.SetEvents(events);
        await ShowLastWrite();
    }

    private async Task ShowLastWrite()
    {
        if (_rec == null || _state.Selected is not StateRow row) { _state.SetLastWrite([], false); return; }
        var lw = await _rec.LastWrite(row.Variable, _cursor);
        var lines = new List<(string, Color, Font)>();
        if (lw?["found"]?.GetValue<bool>() == true)
        {
            long t = lw["tick"]!.GetValue<long>();
            string origin = lw["origin"]?.GetValue<string>() switch
            {
                "program" => "pelo programa",
                "system" => "pelo BIOS/DOS a pedido desta instrução",
                _ => "pelo depurador",
            };
            lines.Add(($"A  {lw["src"]?.GetValue<string>()}  {lw["text"]?.GetValue<string>()}", Theme.Ink, Theme.Data));
            string old = lw["old_hex"]?.GetValue<string>() ?? "";
            lines.Add(($"{(old.Length > 0 ? FlowRecording.ValueText(old) : "?")} → {FlowRecording.ValueText(lw["new_hex"]?.GetValue<string>() ?? "")}  ({origin})", Theme.Mut, Theme.UiSmall));
            lines.Add(($"instrução {(t - _rec.BaseTick).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} · {(_cursor - t).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} instruções antes deste ponto", Theme.Dim, Theme.UiTiny));
            _state.SetLastWrite(lines, true);
        }
        else
        {
            long since = lw?["since"]?.GetValue<long>() ?? 0;
            lines.Add((since == 0 ? "A  nunca escrita desde o início da gravação" : "A  nenhuma escrita guardada no anel", Theme.Mut, Theme.UiSmall));
            lines.Add((since == 0 ? "(valor que a memória tinha ao começar a gravar)" : $"(o anel guarda desde a instrução {since.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))})", Theme.Dim, Theme.UiTiny));
            _state.SetLastWrite(lines, false);
        }
    }
}
