using System.Globalization;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace TimeFlow;

/// <summary>Janela do TimeFlow com uma gravacao (layout da v3, modo "Gravacao"): tela refeita da gravacao,
/// fluxo em raias, codigo com passagens, estado + ultima escrita e linha do tempo. Anda por bloco, por frame
/// (passagens pelo marcador) e reproduz. Tudo vem do nucleo (flow_*), sem o projeto.</summary>
public sealed partial class TimeFlowForm : Form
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
    private readonly string? _startFile;

    private readonly TfButton _open = new("⤒", "Abrir…", "^O", "Abrir uma gravação do TimeFlow (.tflow)");
    private readonly TfButton _save = new("⤓", "Salvar…", "^S", "Salvar esta gravação num arquivo .tflow (abre depois sem o projeto)");
    private readonly TfButton _prevB = new("⏮", "", "←", "Bloco anterior");
    private readonly TfButton _prevF = new("◀", "", "⇧←", "Frame anterior");
    private readonly TfButton _play = new("▶", "Reproduzir", "", "Reproduzir a gravação (espaço): um frame por passo; sem marcador de frame, 1/600 da gravação por passo", Theme.Ok);
    private readonly TfButton _nextF = new("▶", "", "⇧→", "Próximo frame");
    private readonly TfButton _nextB = new("⏭", "", "→", "Próximo bloco");
    private readonly TfButton _compareBtn = new("⇄", "A × B", "C", CompareTip);
    private readonly TfButton _markBtn = new("⚑", "Marcar", "M", MarkTip);
    private readonly TfButton _wholeBtn = new("✕", "Gravação completa", "Esc", WholeTip, Theme.Warn);
    public const string CompareTip = "Comparar dois trechos desta gravação (A × B), alinhados por uma função: cada entrada nela começa um trecho; as marcas (⚑) também dividem trechos";
    public const string CompareExitTip = "Sair do A × B (C): volta à gravação completa, no mesmo ponto; C de novo volta à mesma comparação";
    public const string WholeTip = "Sair do A × B (Esc): volta à gravação completa, no mesmo ponto (os cartões A e B também têm \"gravação inteira\" no menu)";
    public const string WholeItem = "✕ Gravação inteira (sair do A × B)";
    public const string MarkTip = "Marcar este ponto (M): as marcas dividem a gravação em trechos para comparar; num ponto marcado, desmarca. Salvar… guarda as marcas no arquivo";
    private CompareResult? _cmp;
    private CompareAtInfo? _cmpAt;
    private char _side = 'a';
    private long _other;
    private long? _alignAddr;
    private List<Stretch> _entries = [];
    private (Stretch A, Stretch B)? _lastPair;
    private string _codeKey = "";
    private readonly DosScreenView _screenB = new() { Dock = DockStyle.Right, Visible = false };
    private readonly Panel _screenGap = new() { Dock = DockStyle.Right, Width = Theme.S(10), BackColor = Theme.Panel, Visible = false };
    private readonly CompareLanes _cmpLanes = new() { Dock = DockStyle.Fill, Visible = false };
    private readonly TopStrip _top;
    private readonly FlowPane _paneScreen = new("Tela") { Crumb = "neste ponto", Chip = "tela do emulador" };
    private readonly FlowPane _paneFlow = new("Fluxo");
    private readonly FlowPane _paneCode = new("Código") { Chip = "passagens · A" };
    private readonly FlowPane _paneState = new("Estado") { Crumb = "qualquer endereço", Chip = "+ fixar" };
    private readonly FlowPane _paneTime = new("Linha do tempo") { Crumb = "DOS · histórico do emulador · cada instrução · memória e tela" };
    private readonly DosScreenView _screen = new() { Dock = DockStyle.Fill };
    private readonly CaptureView _capture = new() { Dock = DockStyle.Fill, Visible = false };
    private readonly CaptureView _captureB = new() { Dock = DockStyle.Right, Visible = false };
    private readonly DataView _data = new() { Dock = DockStyle.Fill, Visible = false };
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
    public CaptureView CaptureScreen => _capture;
    public CaptureView CaptureScreenB => _captureB;
    public DataView DataPanel => _data;
    public StateView StateView => _state;
    public FlowLanes LanesView => _lanes;
    public PassCode CodeView => _code;
    public string PositionText => _top.PosBig + " · " + _top.PosSmall;
    public CompareResult? Comparison => _cmp;
    public CompareAtInfo? CompareAtNow => _cmpAt;
    public char Side => _side;
    /// <summary>Comparando, o cursor esta na parte alinhada de A ou de B (fora delas o fluxo e o normal).</summary>
    public bool InPass => _cmp != null && _cmpAt != null;
    public long TickA => InPass && _side == 'b' ? _other : _cursor;
    public long TickB => InPass ? (_side == 'b' ? _cursor : _other) : _cursor;
    public TfButton WholeButton => _wholeBtn;
    public CompareLanes CompareLanesView => _cmpLanes;
    public DosScreenView ScreenViewB => _screenB;
    public TimelineView TimeView => _time;
    public TopStrip TopView => _top;
    public string Status => _paneTime.Crumb;
    /// <summary>O chip do marcador de frame na linha do tempo ("⧗ marcador de frame: … · trocar ▾").</summary>
    public string FrameChip => _paneTime.Chip;

    public TimeFlowForm(string? file, LiveStart? live = null)
    {
        _startFile = file;
        _liveStart = live;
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
        _top = new TopStrip([_livePause, _liveStop, _wholeBtn, _open, _save, _compareBtn, _markBtn], [_prevB, _prevF, _play, _nextF, _nextB]);
        ShowButton(_wholeBtn, false);
        _wholeBtn.KeepLabel = true;
        ShowButton(_livePause, false);
        ShowButton(_liveStop, false);
        // ordem de encaixe: legenda embaixo, B a direita, o vao entre as duas telas, A no resto
        _paneScreen.Controls.Add(_screen);
        _paneScreen.Controls.Add(_capture);
        _paneScreen.Controls.Add(_data);
        _paneScreen.Controls.Add(_screenGap);
        _paneScreen.Controls.Add(_screenB);
        _paneScreen.Controls.Add(_captureB);
        _paneScreen.Controls.Add(_chips);
        _paneScreen.Controls.Add(_screenCaption);
        _paneScreen.Resize += (_, _) => _screenB.Width = _captureB.Width = (_paneScreen.ClientSize.Width - _screenGap.Width) / 2;
        _paneFlow.Controls.Add(_lanes);
        _paneFlow.Controls.Add(_cmpLanes);
        _paneCode.Controls.Add(_code);
        _paneState.Controls.Add(_state);
        _paneTime.Controls.Add(_time);
        Controls.AddRange([_top, _live, _paneScreen, _paneFlow, _paneCode, _paneState, _paneTime]);
        _live.Visible = false;
        _data.WriteClicked += t => _ = Guard(() => MoveTo(t));
        _livePause.Click += async (_, _) => await Guard(ToggleLivePause);
        _liveStop.Click += async (_, _) => await Guard(StopLive);
        _liveTimer.Tick += async (_, _) => await Guard(PollLive);

        _open.Click += async (_, _) => await Guard(OpenDialog);
        _save.Click += async (_, _) => await Guard(SaveDialog);
        _prevB.Click += async (_, _) => await Guard(() => Step(-1, frame: false));
        _nextB.Click += async (_, _) => await Guard(() => Step(1, frame: false));
        _prevF.Click += async (_, _) => await Guard(() => Step(-1, frame: true));
        _nextF.Click += async (_, _) => await Guard(() => Step(1, frame: true));
        _play.Click += (_, _) => TogglePlay();
        _playTimer.Tick += async (_, _) => await Guard(PlayTick);
        _time.Seek += t => _ = Guard(() => SeekTimeline(t));
        _compareBtn.Click += async (_, _) => await Guard(ToggleCompare);
        _wholeBtn.Click += async (_, _) => await Guard(ExitCompare);
        _markBtn.Click += async (_, _) => await Guard(ToggleMark);
        _cmpLanes.ColumnClicked += (side, tick) => _ = Guard(() => MoveTo(side, tick));
        _state.DivergenceAction += (d, act) => _ = Guard(() => OnDivergence(d, act));
        _top.CardAClicked += () => ShowStretchMenu('a');
        _top.CardBClicked += () => ShowStretchMenu('b');
        _top.AlignClicked += ShowAlignMenu;
        _lanes.RunClicked += r => _ = Guard(() => MoveTo(r.Tick));
        _code.LineClicked += line => _ = Guard(() => GoToPass(_code.File, line, forward: true));
        _code.LineMenu += (line, pt) => ShowLineMenu(line, pt);
        _state.SelectionChanged += row => _ = Guard(ShowSelected);
        _state.GoToWrite += () => _ = Guard(GoToLastWrite);
        _paneState.ChipClicked += () => _ = Guard(PinVariable);
        _paneTime.ChipClicked += ShowFrameMenu;
        WireOverlay();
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
                {
                    _screen.SetFont(Convert.FromBase64String(b64));
                    _screenB.SetFont(Convert.FromBase64String(b64));
                }
            }
            catch (BackendException) { }
            if (_startFile != null) await OpenFile(_startFile);
            else if (_liveStart != null) await StartLive(_liveStart);
        });
    }

    protected override void OnFormClosed(FormClosedEventArgs e)
    {
        _playTimer.Stop();
        _liveTimer.Stop();
        UnregisterMarkHotkey();
        _backend?.Dispose();
        base.OnFormClosed(e);
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_top == null) return;
        int gap = Theme.S(8), w = ClientSize.Width, h = ClientSize.Height;
        _top.SetBounds(gap, gap / 2, w - 2 * gap, Theme.S(54));
        _live.SetBounds(0, _top.Bottom, w, Math.Max(Theme.S(200), h - _top.Bottom));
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
        bool has = _rec != null && !_live.Visible;
        foreach (var b in new[] { _save, _prevB, _nextB, _play, _compareBtn, _markBtn, _wholeBtn }) b.Enabled = has;
        _prevF.Enabled = _nextF.Enabled = has && _rec!.Frames.Count > 0;
        _markBtn.Enabled = has || _live.Visible;
        _open.Enabled = !_live.Visible;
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
        Text = $"TimeFlow · {Path.GetFileName(_rec.Program)} · {_rec.WhereText}";
        if (_cmp == null) _top.CardSub = $"{FlowRecording.Count(_rec.NowTick - _rec.BaseTick)} instruções · {_rec.WhereText}";
        _top.Changed();
        _paneTime.Crumb = "salvo em " + dlg.FileName + " (a gravação inteira" + (_rec.Marks.Count > 0 ? " e as marcas" : "") + ")";
    }

    /// <summary>Abre um .tflow (no mesmo nucleo: flow_open troca a gravacao) e vai ao inicio.</summary>
    public async Task OpenFile(string path)
    {
        _backend ??= new Backend();
        StopPlay();
        LeaveCompare();
        _lastPair = null;
        _alignAddr = null;
        _rec = await FlowRecording.Open(_backend, path);
        await ShowRecording();
    }

    /// <summary>Mostra a gravacao carregada em _rec (de arquivo ou do programa ao vivo) a partir do inicio.</summary>
    private async Task ShowRecording()
    {
        if (_rec == null) return;
        _screen.Visible = !_rec.IsX64;
        _capture.Visible = _data.Visible = false;
        LoadView();
        _time.SetMarks(_rec.Marks.ToList());
        string where = _rec.WhereText;
        Text = $"TimeFlow · {Path.GetFileName(_rec.Program)} · {where}";
        _top.HasRecording = true;
        _top.PillText = "GRAVAÇÃO";
        _top.PillSub = MachineText(_rec);
        _top.CardTitle = Path.GetFileName(_rec.Program);
        long n = _rec.NowTick - _rec.BaseTick;
        _top.CardSub = $"{n.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} instruções · {where}";
        _paneTime.Crumb = _rec.IsX64
            ? "x86-64 · blocos e diário de escritas do código do projeto" + (_rec.Captures > 0 ? " · janela capturada por frame" : " · console: painel de dados")
            : "DOS · histórico do emulador · cada instrução · memória e tela";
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
            var row = new StateRow(v) { InitialHex = await _rec.Value(v, _rec.BaseTick), Outside = _rec.HasOutside(v) };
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
        await PinSpec(text);
    }

    /// <summary>Fixa no Estado o simbolo ou endereco do texto (como \"+ fixar\"); devolve o simbolo, ou null se invalido.
    /// Os fixados ficam no estado da janela (arquivo e programa).</summary>
    public async Task<SymbolInfo?> PinSpec(string text)
    {
        if (_rec == null) return null;
        var v = _rec.ParseVariable(text);
        if (v == null) { _paneTime.Crumb = $"\"{text}\": símbolo ou endereço inválido"; return null; }
        if (!_pinned.Any(p => p.Addr == v.Addr && p.Size == v.Size)) _pinned.Add(v);
        SaveView();
        await LoadRows(_state.Rows.Select(r => r.Variable).Where(x => !_pinned.Contains(x)));
        await Show(_cursor);
        int i = _state.Rows.ToList().FindIndex(r => r.Variable.Addr == v.Addr && r.Variable.Size == v.Size);
        if (i >= 0) _state.Select(i);
        return v;
    }

    private string? Prompt(string title, string label, string button = "Fixar")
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
        var ok = new NeonButton("✓", button) { Location = new Point(Theme.S(360), Theme.S(76)) };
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
        _pending = ClampTick(tick);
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

    /// <summary>O cursor anda pela gravacao inteira, tambem comparando (FX4d): dentro da parte alinhada de A ou B o fluxo
    /// mostra os dois lados; fora delas, o fluxo normal.</summary>
    private long ClampTick(long tick) => _rec!.Clamp(tick);

    public async Task MoveTo(char side, long tick)
    {
        if (_cmp != null) _side = side;
        await MoveTo(tick);
    }

    private Task SeekTimeline(long tick) => MoveTo(tick);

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
        if (_liveStart != null && (keyData == Keys.F6 || keyData == Keys.M && _live.Visible))
        {
            _ = Guard(keyData == Keys.F6 ? ToggleLivePause : MarkLive);
            return true;
        }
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
            Keys.C => ToggleCompare,
            Keys.M => ToggleMark,
            Keys.Escape when _cmp != null => ExitCompare,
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
            what = loop != null ? $"{loop.Label} · {loop.Src}" : _rec.NameOf(a);
        }
        _paneTime.Chip = $"⧗ marcador de frame: {what} · {_rec.Frames.Count} frames · trocar ▾";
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
        menu.Items.Add(new ToolStripMenuItem("outra linha: botão direito nela no código → ⧗ Usar como marcador de frame") { Enabled = false });
        menu.Items.Add(new ToolStripMenuItem(_rec.FileOnDisk is string f ? $"a troca é salva em {Path.GetFileName(f)}" : "a troca vale para esta gravação (Salvar… guarda com ela)") { Enabled = false });
        menu.Show(_paneTime, new Point(_paneTime.ChipBounds.Left, _paneTime.ChipBounds.Bottom));
    }

    /// <summary>Troca o marcador de frame: na propria gravacao e no arquivo dela (reabrir mostra o mesmo); "nenhum" e,
    /// com o programa ainda rodando, so nesta janela.</summary>
    public async Task SetFrame(long? addr) => await ChangeFrame(addr, null, 0);

    public async Task ChangeFrame(long? addr, string? file, int line)
    {
        if (_rec == null) return;
        string note;
        if (addr == null && file == null)
        {
            await _rec.SetFrameMarker((long?)null);
            note = "sem marcador: só nesta janela (o arquivo guarda o marcador anterior)";
        }
        else
        {
            try
            {
                string? saved = await _rec.ChangeFrameMarker(addr, file, line);
                note = saved != null ? $"marcador de frame trocado e salvo em {Path.GetFileName(saved)} · reabrir mostra o mesmo"
                                     : "marcador de frame trocado na gravação (Salvar… guarda com ele)";
            }
            catch (BackendException ex)
            {
                if (file != null) await _rec.SetFrameMarker(file, line); else await _rec.SetFrameMarker(addr);
                note = "marcador trocado só nesta janela: " + ex.Message;
            }
        }
        AfterFrameChange();
        await Show(_cursor);
        _paneTime.Crumb = note;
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
        mark.Click += async (_, _) => await Guard(() => ChangeFrame(null, file, line));
        menu.Items.AddRange([next, prev, new ToolStripSeparator(), mark]);
        menu.Show(_code, pt);
    }

    // ───────────── comparar A × B ─────────────

    public async Task ToggleCompare()
    {
        if (_rec == null) return;
        if (_cmp != null) { await ExitCompare(); return; }
        if (_lastPair is var (a, b)) { await CompareStretches(a, b); return; }
        await EnterCompare(null);
    }

    /// <summary>Entra no modo comparar alinhando pela funcao (null = a sugerida pelo nucleo: entre as que entraram menos
    /// vezes, 2 ou mais, a primeira cuja comparacao mostra uma escrita desviada): A = 1a entrada, B = 2a. Sem funcao que
    /// repita, usa os trechos entre marcas.</summary>
    public async Task EnterCompare(long? align)
    {
        if (_rec == null) return;
        if (align == null && _alignAddr == null)
        {
            _paneTime.Crumb = "procurando a função para alinhar A × B…";
            await _rec.SuggestAlign();
        }
        _alignAddr = align ?? _alignAddr ?? _rec.SuggestedAlign;
        _entries = _alignAddr is long addr ? await _rec.Entries(addr) : [];
        var choices = _entries.Count >= 2 ? _entries : FlowRecording.MarkStretches(_rec.Marks, _rec.NowTick);
        if (choices.Count < 2)
        {
            _paneTime.Crumb = "nada para comparar: nenhuma função entrou mais de uma vez; marque dois pontos (⚑ Marcar) para dividir a gravação em trechos";
            return;
        }
        await CompareStretches(choices[0], choices[1]);
    }

    private string AlignName() =>
        _rec?.Candidates.FirstOrDefault(c => c.Addr == _alignAddr)?.Function ?? (_alignAddr is long a ? $"0x{a:X}" : "marcas");

    public async Task CompareStretches(Stretch a, Stretch b)
    {
        if (_rec == null) return;
        StopPlay();
        _paneTime.Crumb = "comparando A × B…";
        _cmp = await _rec.Compare(a, b, AlignName());
        _lastPair = (a, b);
        _side = 'a';
        _codeKey = "";
        _state.SetCompare(_cmp);
        _screenB.Width = _captureB.Width = (_paneScreen.ClientSize.Width - _screenGap.Width) / 2;
        ShowButton(_wholeBtn, true);
        _compareBtn.SetTip(CompareExitTip);
        _time.SetPasses(_alignAddr != null && _entries.Count >= 2 ? _entries : FlowRecording.MarkStretches(_rec.Marks, _rec.NowTick),
            _cmp.AlignedToA, _cmp.AlignedToB);
        _top.CardTitle = "A · " + a.Name;
        _top.CardSub = $"{FlowRecording.Count(a.To - a.From)} instr. · desde {FlowRecording.Count(a.From - _rec.BaseTick)}";
        _top.CardBTitle = "B · " + b.Name;
        _top.CardBSub = $"{FlowRecording.Count(b.To - b.From)} instr. · desde {FlowRecording.Count(b.From - _rec.BaseTick)}";
        _top.AlignText = $"alinhado: {_cmp.Align} ▾";
        _top.PillText = "A × B";
        _top.PillSub = "";
        Compact(true);
        _top.Changed();
        int n = _cmp.Divergences.Count;
        _paneTime.Crumb = n == 0 ? "A × B: nenhuma divergência que possa causar erro"
            : $"A × B: {n} {(n == 1 ? "divergência" : "divergências")} · {_cmp.OnlyCount} trechos que só um lado executou";
        await MoveTo('a', a.From);
    }

    /// <summary>Volta ao modo Gravacao (uma gravacao), sem mexer no cursor.</summary>
    private void LeaveCompare()
    {
        _cmp = null;
        _cmpAt = null;
        _side = 'a';
        _codeKey = "";
        _state.SetCompare(null);
        _screenB.Visible = _captureB.Visible = _screenGap.Visible = _cmpLanes.Visible = false;
        _lanes.Visible = true;
        _time.SetCompare(null, null, 0, []);
        _time.SetPasses([], 0, 0);
        ShowButton(_wholeBtn, false);
        _compareBtn.SetTip(CompareTip);
        _top.CardBTitle = null;
        Compact(false);
        _top.PillText = "GRAVAÇÃO";
        _top.PillSub = _rec != null ? MachineText(_rec) : "";
        if (_rec != null)
        {
            _top.CardTitle = Path.GetFileName(_rec.Program);
            _top.CardSub = $"{FlowRecording.Count(_rec.NowTick - _rec.BaseTick)} instruções · {_rec.WhereText}";
        }
        _top.Changed();
    }

    /// <summary>Com os dois cartoes no topo nao cabe tudo: Abrir, Salvar e Marcar ficam so com o icone.</summary>
    private void Compact(bool on)
    {
        _open.SetLabel("⤒", on ? "" : "Abrir…");
        _save.SetLabel("⤓", on ? "" : "Salvar…");
        _markBtn.SetLabel("⚑", on ? "" : "Marcar");
        _open.Kbd = on ? "" : "^O";
        _save.Kbd = on ? "" : "^S";
        foreach (var b in new[] { _open, _save }) b.Width = b.Measure();
    }

    /// <summary>Sai do A × B (✕ Gravação completa, Esc, C, ou "gravação inteira" nos cartões): a gravação inteira, no mesmo
    /// ponto; C volta à mesma comparação.</summary>
    public async Task ExitCompare()
    {
        if (_cmp == null) return;
        long tick = _cursor;
        LeaveCompare();
        await MoveTo(tick);
        _paneTime.Crumb = $"gravação completa · {FlowRecording.Count(_rec!.NowTick - _rec.BaseTick)} instruções · C volta à mesma comparação A × B";
    }

    private void ShowStretchMenu(char side)
    {
        if (StretchMenu(side) is not { } menu) return;
        var r = side == 'a' ? _top.CardABounds : _top.CardBBounds;
        menu.Show(_top, new Point(r.Left, r.Bottom));
    }

    /// <summary>Menu do cartao A ou B: sair para a gravacao inteira, as entradas da funcao de alinhamento e os trechos entre
    /// marcas.</summary>
    public ContextMenuStrip? StretchMenu(char side)
    {
        if (_rec == null || _cmp == null) return null;
        var menu = Theme.MakeMenu();
        var whole = new ToolStripMenuItem(WholeItem);
        whole.Click += async (_, _) => await Guard(ExitCompare);
        menu.Items.Add(whole);
        menu.Items.Add(new ToolStripSeparator());
        var current = _cmp.Of(side);
        void Add(Stretch s)
        {
            var item = new ToolStripMenuItem($"{s.Name} · {FlowRecording.Count(s.To - s.From)} instr.") { Checked = s == current };
            item.Click += async (_, _) => await Guard(() => side == 'a' ? CompareStretches(s, _cmp!.B) : CompareStretches(_cmp!.A, s));
            menu.Items.Add(item);
        }
        foreach (var s in _entries.Take(30)) Add(s);
        var marks = FlowRecording.MarkStretches(_rec.Marks, _rec.NowTick);
        if (marks.Count > 0 && _entries.Count > 0) menu.Items.Add(new ToolStripSeparator());
        foreach (var s in marks.Take(30)) Add(s);
        if (menu.Items.Count == 2) menu.Items.Add(new ToolStripMenuItem("nenhum trecho: marque pontos (⚑)") { Enabled = false });
        return menu;
    }

    private void ShowAlignMenu()
    {
        if (_rec == null) return;
        var menu = Theme.MakeMenu();
        foreach (var c in _rec.Candidates.Take(20))
        {
            var item = new ToolStripMenuItem($"{c.Function} · {c.Entries} entradas" + (c.Addr == _rec.SuggestedAlign ? " (sugerida)" : ""))
            { Checked = c.Addr == _alignAddr };
            item.Click += async (_, _) => await Guard(() => EnterCompare(c.Addr));
            menu.Items.Add(item);
        }
        if (_rec.Candidates.Count == 0) menu.Items.Add(new ToolStripMenuItem("nenhuma função entrou mais de uma vez") { Enabled = false });
        menu.Show(_top, new Point(_top.AlignBounds.Left, _top.AlignBounds.Bottom));
    }

    /// <summary>Botoes do cartao de divergencia: o ponto (A), a escrita que foi para outro lugar (B), o trecho que so
    /// um lado executou e a ultima escrita em B (antes do trecho B: o cursor vai la, fora de A e B, no fluxo normal).</summary>
    public async Task OnDivergence(DivergenceInfo d, string action)
    {
        if (_cmp == null) return;
        switch (action)
        {
            case "point":
                await MoveTo('a', d.A.Tick);
                break;
            case "moved" when d.Moved is MovedInfo m:
                await MoveTo('b', m.B.Tick);
                break;
            case "only" when d.Only is int o && o < _cmp.Only.Count:
                await MoveTo(_cmp.Only[o].Side[0], _cmp.Only[o].From);
                break;
            case "write" when d.B.LastWrite is WriteInfo w:
                await MoveTo(w.Tick);
                if (!InPass)
                    _paneTime.Crumb = $"a última escrita de {d.Symbol} em B ({w.Src}) é anterior ao trecho B: fora de A e B o fluxo é o normal";
                break;
        }
    }

    // ───────────── marcas ─────────────

    public async Task ToggleMark()
    {
        if (_rec == null) return;
        if (_rec.Marks.Any(m => m.Tick == _cursor)) { await _rec.Unmark(_cursor); AfterMarks("marca removida"); return; }
        string? label = Prompt("Marcar", "Nome da marca (opcional):", "Marcar");
        if (label == null) return;
        await AddMark(_cursor, label.Trim());
    }

    public async Task AddMark(long tick, string label)
    {
        if (_rec == null) return;
        await _rec.Mark(tick, label);
        AfterMarks($"⚑ marcado na instr. {FlowRecording.Count(tick - _rec.BaseTick)} (Salvar… guarda as marcas no arquivo)");
    }

    private void AfterMarks(string status)
    {
        _time.SetMarks(_rec!.Marks.ToList());
        _paneTime.Crumb = status;
    }

    // ───────────── mostrar um ponto ─────────────

    private async Task Show(long tick)
    {
        if (_rec == null) return;
        var at = await _rec.At(tick, Around);
        _at = at;
        _cursor = tick;
        _cmpAt = null;
        if (_cmp != null && _cmp.SideAt(tick) is char side)
        {
            _side = side;
            _cmpAt = await _rec.CompareAt(_side, tick, Around);
            _other = _cmpAt.OtherTick;
        }
        bool pass = InPass;
        // na parte alinhada: as duas telas (DOS) ou as duas capturas (x86-64 com janela); fora dela, uma so
        _screenB.Visible = pass && !_rec.IsX64;
        _captureB.Visible = pass && _rec.IsX64 && _rec.Captures > 0;
        _screenGap.Visible = _screenB.Visible || _captureB.Visible;
        _cmpLanes.Visible = pass;
        _lanes.Visible = !pass;
        if (_rec.IsX64) await ShowX64Screen(tick);
        else
        {
            if (await _rec.Screen(TickA) is JsonObject scr) ApplyScreen(_screen, scr);
            if (pass && await _rec.Screen(TickB) is JsonObject scrB) ApplyScreen(_screenB, scrB);
        }
        foreach (var row in _state.Rows)
        {
            row.HexA = await _rec.Value(row.Variable, TickA);
            row.Value = FlowRecording.ValueText(row.HexA);
            row.HexB = pass ? await _rec.Value(row.Variable, TickB) : "";
            row.ValueB = pass ? FlowRecording.ValueText(row.HexB) : "";
            row.ChangedJustBefore = row.Changes?.Any(c => c.Tick == tick - 1) == true;
            row.Stale = _rec.StaleAt(row.Variable, TickA) != null;
        }
        _state.SetTime(_rec.BaseTick, _rec.NowTick, tick);
        await ShowLastWrite();
        if (pass) _cmpLanes.SetColumns(_cmpAt!.Columns, _cmpAt.Current, _side);
        else _lanes.SetRuns(at.Runs, at.Current);
        await ShowCode(at);
        _time.SetCursor(tick);
        if (_cmp != null) _time.SetCompare(_cmp.A, _cmp.B, pass ? _other : -1, _cmp.Divergences.Select(d => d.A.Tick).ToList());
        long frame = _rec.DisplayFrame(tick);
        string fn = _rec.FrameAddr == null ? "SEM FRAME" : $"FRAME {frame}";
        _paneFlow.Crumb = string.Join(" › ", new[] { _rec.FrameAddr == null ? "" : $"frame {frame}", at.Function, at.Label != at.Function ? AtInfo.ShortLabel(at.Function, at.Label) : "" }.Where(s => s.Length > 0));
        _paneFlow.Chip = at.End ? "fim da gravação" : at.Src;
        _top.PosBig = at.End ? "FIM" : fn;
        string block = at.RunIndex is long ri ? $"bloco {(ri + 1).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}/{_rec.Runs.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} · " : "";
        _top.PosSmall = $"{block}instr. {(tick - _rec.BaseTick).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}/{(_rec.NowTick - _rec.BaseTick).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))}";
        if (pass)
        {
            _top.PosBig = $"{char.ToUpperInvariant(_side)} · {(at.End ? "FIM" : fn)}";
            _top.PosSmall = $"instr. A {FlowRecording.Count(TickA - _cmp!.A.From)}/{FlowRecording.Count(_cmp.A.To - _cmp.A.From)} · " +
                            $"B {FlowRecording.Count(TickB - _cmp.B.From)}/{FlowRecording.Count(_cmp.B.To - _cmp.B.From)}";
        }
        else if (_cmp != null)
        {
            string where = InStretchCut(tick) is char c ? $"{char.ToUpperInvariant(c)} depois da parte alinhada" : "fora de A e B";
            _top.PosSmall = $"{where} · instr. {FlowRecording.Count(tick - _rec.BaseTick)}/{FlowRecording.Count(_rec.NowTick - _rec.BaseTick)}";
        }
        if (_cmp != null) _paneFlow.Chip = (pass ? $"{char.ToUpperInvariant(_side)} × {(_side == 'a' ? 'B' : 'A')} alinhados · " : "fluxo normal · ") + _paneFlow.Chip;
        _top.Changed();
        UpdateOverlay();
        if (!_rec.IsX64)
            _screenCaption.Text = pass
                ? $"A (esquerda) e B (direita) no mesmo ponto do fluxo · antes de {at.Src} em {char.ToUpperInvariant(_side)} · telas refeitas da gravação"
                : (at.End ? "fim da gravação · " : $"antes de {at.Src} · ") +
                  "tela do emulador refeita da gravação (memória de vídeo, modo e paleta gravados)";
    }

    /// <summary>O lado cujo trecho contem o tick depois da parte alinhada (trecho cortado no limite de pedacos), ou null.</summary>
    private char? InStretchCut(long tick)
    {
        if (_cmp == null) return null;
        if (tick >= _cmp.AlignedToA && tick < _cmp.A.To) return 'a';
        if (tick >= _cmp.AlignedToB && tick < _cmp.B.To) return 'b';
        return null;
    }

    private void ApplyScreen(DosScreenView view, JsonObject res) => ApplyScreenTo(view, res);

    private void ApplyScreenTo(DosScreenView view, JsonObject res)
    {
        int mode = res["mode"]?.GetValue<int>() ?? 3;
        var cur = res["cursor"]?.AsArray();
        if (mode == 0x13 && res["pixels"] is { } px)
        {
            var pal = (res["palette"]?.AsArray() ?? []).Select(c => (c![0]!.GetValue<int>(), c[1]!.GetValue<int>(), c[2]!.GetValue<int>())).ToList();
            view.SetGraphics(Convert.FromBase64String(px.GetValue<string>()), pal);
        }
        else if (res["cells"] is { } cells)
            view.SetText(mode, res["cols"]?.GetValue<int>() ?? 80, res["rows"]?.GetValue<int>() ?? 25,
                Convert.FromBase64String(cells.GetValue<string>()), cur?[0]?.GetValue<int>() ?? 0, cur?[1]?.GetValue<int>() ?? 0);
        if (view == _screen) _paneScreen.Chip = (InPass ? "A e B · " : "") + (mode == 0x13 ? "tela do emulador · 13h" : $"tela do emulador · texto {view.Columns}×{view.Rows}");
    }

    private async Task ShowCode(AtInfo at)
    {
        if (_rec == null) return;
        string? file = at.File ?? at.Run?.File ?? at.Runs.LastOrDefault()?.File;
        string key = file + (InPass ? $"|{_cmp!.A.From}:{_cmp.B.From}" : "");
        if (file != null && key != _codeKey)
        {
            _codeKey = key;
            static Dictionary<int, long> Of(Dictionary<(string File, int Line), long> all, string f) =>
                all.Where(h => string.Equals(h.Key.File, f, StringComparison.OrdinalIgnoreCase)).ToDictionary(h => h.Key.Line, h => h.Value);
            if (InPass) _code.SetSource(file, await _rec.Source(file), Of(_cmp!.HitsA, file), Of(_cmp.HitsB, file));
            else _code.SetSource(file, await _rec.Source(file), Of(_rec.Hits, file));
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
        _paneCode.Chip = InPass ? "passagens · A · B" : "passagens";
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
                "outside" => "achado na pausa ao vivo",
                _ => "pelo depurador",
            };
            bool isOutside = lw["origin"]?.GetValue<string>() == "outside";
            string place = isOutside ? FlowRecording.OutsideTitle : $"{lw["src"]?.GetValue<string>()}  {lw["text"]?.GetValue<string>()}";
            lines.Add(((InPass ? $"{char.ToUpperInvariant(_side)}  " : "") + place, isOutside ? Theme.Warn : Theme.Ink, Theme.Data));
            string old = lw["old_hex"]?.GetValue<string>() ?? "";
            lines.Add(($"{(old.Length > 0 ? FlowRecording.ValueText(old) : "?")} → {FlowRecording.ValueText(lw["new_hex"]?.GetValue<string>() ?? "")}  ({origin})", Theme.Mut, Theme.UiSmall));
            lines.Add(($"instrução {(t - _rec.BaseTick).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} · {(_cursor - t).ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))} instruções antes deste ponto", Theme.Dim, Theme.UiTiny));
            AddOutsideLines(lw, lines);
            _state.SetLastWrite(lines, true);
        }
        else
        {
            long since = lw?["since"]?.GetValue<long>() ?? 0;
            string sidePrefix = InPass ? $"{char.ToUpperInvariant(_side)}  " : "";
            lines.Add((sidePrefix + (since == 0 ? "nunca escrita desde o início da gravação" : "nenhuma escrita guardada no anel"), Theme.Mut, Theme.UiSmall));
            lines.Add((since == 0 ? "(valor que a memória tinha ao começar a gravar)" : $"(o anel guarda desde a instrução {since.ToString("N0", CultureInfo.GetCultureInfo("pt-BR"))})", Theme.Dim, Theme.UiTiny));
            AddOutsideLines(lw, lines);
            _state.SetLastWrite(lines, false);
        }
    }

    /// <summary>Escrita fora do codigo do projeto (x86-64): de onde veio o valor ou por que pode estar desatualizado,
    /// e quem pode ter escrito.</summary>
    private void AddOutsideLines(JsonObject? lw, List<(string, Color, Font)> lines)
    {
        if (_rec == null || lw?["outside"] is not JsonObject outside) return;
        foreach (var (text, level) in FlowRecording.OutsideLines(outside, _rec.BaseTick))
            lines.Add(level switch
            {
                0 => (text, Theme.Warn, Theme.UiSmall),
                1 => (text, Theme.Ink, Theme.UiSmall),
                _ => (text, Theme.Dim, Theme.UiTiny),
            });
    }
}
