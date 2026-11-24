using System.Diagnostics;
using System.Globalization;
using Microsoft.Win32;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

public sealed class MainForm : Form
{
    private Backend? _backend;
    private string? _root;
    private string? _program;
    private bool _busy;
    private bool _stopped;
    private readonly Dictionary<string, (TabPage Page, CodeView View)> _editors = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, (long Ticks, long Length)> _fileStates = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<(string, int), string> _bpIds = new();
    private List<JsonObject> _findings = [];

    // layout
    private readonly ToolStrip _tools = new() { GripStyle = ToolStripGripStyle.Hidden, ImageScalingSize = new Size(16, 16) };
    private readonly StatusStrip _status = new();
    private readonly ToolStripStatusLabel _stateLabel = new() { Text = "sem projeto", AutoSize = true, TextAlign = ContentAlignment.MiddleLeft, Margin = new Padding(0, 3, 24, 2) };
    private readonly ToolStripStatusLabel _locLabel = new() { Spring = true, TextAlign = ContentAlignment.MiddleLeft };
    private readonly ToolStripStatusLabel _rspLabel = new() { AutoSize = true };
    private readonly TreeView _files = new() { Dock = DockStyle.Fill, HideSelection = false, Font = new Font("Segoe UI", 9f) };
    private readonly ListView _functions = MakeList();
    private readonly TabControl _editorTabs = new() { Dock = DockStyle.Fill };
    private readonly ListView _registers = MakeList();
    private readonly ListView _xmm = MakeList();
    private readonly ListView _frames = MakeList();
    private readonly ListView _findingsList = MakeList();
    private readonly TextBox _findingDetail = MakeText(readOnly: true);
    private readonly TextBox _output = MakeText(readOnly: true);
    private readonly ListView _disasm = MakeList();
    private readonly ListView _stack = MakeList();
    private readonly TextBox _memAddr = new() { Width = 260, Font = new Font("Consolas", 10f) };
    private readonly TextBox _memory = MakeText(readOnly: true);
    private readonly TextBox _console = MakeText(readOnly: true);
    private readonly TextBox _consoleInput = new() { Dock = DockStyle.Bottom, Font = new Font("Consolas", 10f) };
    private readonly ListView _libs = MakeList();
    private readonly TextBox _explain = MakeText(readOnly: true);
    private readonly ListView _align = MakeList();
    private readonly TabControl _bottomTabs = new() { Dock = DockStyle.Fill };
    private readonly TabPage _tabFindings = new("Achados do analisador");
    private readonly TabPage _tabExplain = new("Explicação do crash");
    private readonly ToolStripButton _btnRun, _btnCont, _btnPause, _btnStop, _btnStep, _btnNext, _btnStepI, _btnNextI, _btnFinish, _btnRebuild;

    public MainForm(string[] args)
    {
        Text = "asmdbg — depurador NASM + C";
        StartPosition = FormStartPosition.CenterScreen;
        var area = Screen.PrimaryScreen?.WorkingArea ?? new Rectangle(0, 0, 1400, 900);
        Size = new Size((int)(area.Width * 0.9), (int)(area.Height * 0.88));
        WindowState = FormWindowState.Maximized;
        KeyPreview = true;
        Icon = SystemIcons.Application;
        Activated += async (_, _) => await Guard(RefreshOpenFiles);

        ToolStripButton B(string text, string tip, Func<Task> act)
        {
            var b = new ToolStripButton(text) { ToolTipText = tip };
            b.Click += async (_, _) => await Guard(act);
            return b;
        }
        var open = B("Abrir projeto…", "Pasta do projeto (CLion/CMake) ou asmdbg.toml (Ctrl+O)", OpenProjectDialog);
        var openExe = B("Executável…", "Escolher o executável a depurar", OpenExeDialog);
        var check = B("Analisar", "Rodar o analisador estático (asmdbg check)", RunCheck);
        var save = B("Salvar", "Salvar arquivo atual (Ctrl+S)", SaveCurrentFile);
        _btnRebuild = B("Limpar e compilar", "Limpa os artefatos do CMake e recompila o projeto", RebuildProject);
        _btnRun = B("▶ Executar", "Iniciar do começo (F5 sem processo)", () => Exec("run"));
        _btnCont = B("⏵ Continuar", "Continuar (F5)", () => Exec("cont"));
        _btnPause = B("⏸ Pausar", "Interromper o programa", Pause);
        _btnStop = B("⏹ Parar", "Encerrar o processo (Shift+F5)", () => Exec("kill"));
        _btnStep = B("Entrar", "Step into (F11)", () => Exec("step"));
        _btnNext = B("Passar", "Step over (F10)", () => Exec("next"));
        _btnStepI = B("Instr. ↓", "Uma instrução, entrando em calls (F7)", () => Exec("stepi"));
        _btnNextI = B("Instr. →", "Uma instrução, sem entrar em calls (F8)", () => Exec("nexti"));
        _btnFinish = B("Sair da função", "Step out (Shift+F11)", () => Exec("finish"));
        var alignBtn = B("Verificar alinhamento", "Executa com breakpoints silenciosos conferindo RSP mod 16 em cada função e call externo", RunAlignCheck);
        var attach = B("Anexar…", "Anexar a um processo em execução (PID)", AttachDialog);
        var clion = B("Abrir no CLion", "Abre o arquivo/linha atual no CLion", OpenInClion);
        _tools.Items.AddRange([open, openExe, new ToolStripSeparator(), check, save, _btnRebuild, new ToolStripSeparator(), _btnRun, _btnCont, _btnPause,
            _btnStop, new ToolStripSeparator(), _btnStep, _btnNext, _btnFinish, _btnStepI, _btnNextI, new ToolStripSeparator(),
            alignBtn, attach, new ToolStripSeparator(), clion]);

        _status.Items.AddRange([_stateLabel, _locLabel, _rspLabel]);

        // esquerda: projeto
        var leftTabs = new TabControl { Dock = DockStyle.Fill };
        var tFiles = new TabPage("Arquivos");
        tFiles.Controls.Add(_files);
        var tFuncs = new TabPage("Funções");
        _functions.Columns.Add("Função", 170);
        _functions.Columns.Add("Arquivo:linha", 140);
        tFuncs.Controls.Add(_functions);
        leftTabs.TabPages.AddRange([tFiles, tFuncs]);
        _files.NodeMouseDoubleClick += async (_, e) => { if (e.Node?.Tag is string p) await Guard(() => OpenFile(p, 0)); };
        _functions.ItemActivate += async (_, _) =>
        {
            if (_functions.SelectedItems.Count == 1 && _functions.SelectedItems[0].Tag is (string p, int l)) await Guard(() => OpenFile(p, l));
        };

        // direita: registradores, xmm, pilha de chamadas
        _registers.Columns.Add("Reg.", 55);
        _registers.Columns.Add("Hex", 150);
        _registers.Columns.Add("Decimal / obs.", 160);
        _xmm.Columns.Add("XMM", 50);
        _xmm.Columns.Add("float[0..3]", 300);
        _frames.Columns.Add("#", 30);
        _frames.Columns.Add("Função", 140);
        _frames.Columns.Add("Onde", 150);
        _frames.Columns.Add("Endereço", 150);
        _frames.ItemActivate += async (_, _) =>
        {
            if (_frames.SelectedItems.Count == 1 && _frames.SelectedItems[0].Tag is (string p, int l)) await Guard(() => OpenFile(p, l, mark: true));
        };
        var rightSplit = new SplitContainer { Dock = DockStyle.Fill, Orientation = Orientation.Horizontal, SplitterWidth = 6 };
        var regGroup = new GroupBox { Text = "Registradores (vermelho = mudou)", Dock = DockStyle.Fill };
        var regInner = new SplitContainer { Dock = DockStyle.Fill, Orientation = Orientation.Horizontal, SplitterWidth = 4 };
        regInner.Panel1.Controls.Add(_registers);
        regInner.Panel2.Controls.Add(_xmm);
        regGroup.Controls.Add(regInner);
        var frameGroup = new GroupBox { Text = "Pilha de chamadas (atravessa funções asm)", Dock = DockStyle.Fill };
        frameGroup.Controls.Add(_frames);
        rightSplit.Panel1.Controls.Add(regGroup);
        rightSplit.Panel2.Controls.Add(frameGroup);

        // baixo: abas
        _findingsList.Columns.Add("Sev.", 60);
        _findingsList.Columns.Add("ID", 70);
        _findingsList.Columns.Add("Arquivo:linha", 170);
        _findingsList.Columns.Add("Função", 160);
        _findingsList.Columns.Add("Mensagem", 700);
        _findingsList.SelectedIndexChanged += (_, _) => ShowFindingDetail();
        _findingsList.ItemActivate += async (_, _) => await Guard(JumpToFinding);
        var fSplit = new SplitContainer { Dock = DockStyle.Fill, SplitterWidth = 5 };
        fSplit.Panel1.Controls.Add(_findingsList);
        fSplit.Panel2.Controls.Add(_findingDetail);
        _tabFindings.Controls.Add(fSplit);
        var tOut = new TabPage("Saída");
        tOut.Controls.Add(_output);
        _disasm.Columns.Add("", 20);
        _disasm.Columns.Add("Endereço", 140);
        _disasm.Columns.Add("Instrução", 360);
        _disasm.Columns.Add("Fonte", 160);
        var tDis = new TabPage("Disassembly");
        tDis.Controls.Add(_disasm);
        _stack.Columns.Add("Endereço", 140);
        _stack.Columns.Add("Valor", 170);
        _stack.Columns.Add("RSP+", 60);
        _stack.Columns.Add("Alinh.", 70);
        _stack.Columns.Add("Frame", 160);
        _stack.Columns.Add("Observação", 420);
        var tStack = new TabPage("Pilha (memória)");
        tStack.Controls.Add(_stack);
        var tMem = new TabPage("Memória");
        var memBar = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true };
        var memRead = new Button { Text = "Ler", AutoSize = true };
        var memWatch = new Button { Text = "Watchpoint (escrita)", AutoSize = true };
        memRead.Click += async (_, _) => await Guard(ReadMemory);
        memWatch.Click += async (_, _) => await Guard(WatchSymbol);
        _memAddr.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(ReadMemory); } };
        memBar.Controls.AddRange([new Label { Text = "Símbolo (ex.: balls@BallDefinition), endereço ou expressão:", AutoSize = true, Margin = new Padding(3, 7, 3, 0) },
            _memAddr, memRead, memWatch]);
        tMem.Controls.Add(_memory);
        tMem.Controls.Add(memBar);
        var tConsole = new TabPage("Console gdb");
        tConsole.Controls.Add(_console);
        tConsole.Controls.Add(_consoleInput);
        _consoleInput.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(ConsoleCommand); } };
        _libs.Columns.Add("DLL / biblioteca carregada", 700);
        _libs.Columns.Add("Origem", 220);
        var tLibs = new TabPage("DLLs");
        tLibs.Controls.Add(_libs);
        _tabExplain.Controls.Add(_explain);
        _align.Columns.Add("Tipo", 70);
        _align.Columns.Add("Arquivo:linha", 170);
        _align.Columns.Add("Função", 150);
        _align.Columns.Add("RSP mod 16", 90);
        _align.Columns.Add("Destino / pilha", 600);
        _align.ItemActivate += async (_, _) =>
        {
            if (_align.SelectedItems.Count == 1 && _align.SelectedItems[0].Tag is (string p, int l)) await Guard(() => OpenFile(p, l, mark: true));
        };
        var tAlign = new TabPage("Alinhamento (runtime)");
        tAlign.Controls.Add(_align);
        _bottomTabs.TabPages.AddRange([_tabFindings, tOut, tDis, tStack, tMem, tConsole, tLibs, _tabExplain, tAlign]);

        // montagem
        var center = new SplitContainer { Dock = DockStyle.Fill, SplitterWidth = 6, FixedPanel = FixedPanel.Panel2 };
        center.Panel1.Controls.Add(_editorTabs);
        center.Panel2.Controls.Add(rightSplit);
        var mainV = new SplitContainer { Dock = DockStyle.Fill, Orientation = Orientation.Horizontal, SplitterWidth = 6, FixedPanel = FixedPanel.Panel2 };
        mainV.Panel1.Controls.Add(center);
        mainV.Panel2.Controls.Add(_bottomTabs);
        var outer = new SplitContainer { Dock = DockStyle.Fill, SplitterWidth = 6, FixedPanel = FixedPanel.Panel1 };
        outer.Panel1.Controls.Add(leftTabs);
        outer.Panel2.Controls.Add(mainV);
        Controls.Add(outer);
        Controls.Add(_tools);
        Controls.Add(_status);
        Shown += (_, _) =>
        {
            outer.SplitterDistance = 280;
            mainV.SplitterDistance = Math.Max(200, mainV.Height - 290);
            center.SplitterDistance = Math.Max(300, center.Width - 470);
            rightSplit.SplitterDistance = Math.Max(150, rightSplit.Height * 58 / 100);
            regInner.SplitterDistance = Math.Max(100, regInner.Height - 120);
            fSplit.SplitterDistance = Math.Max(300, fSplit.Width * 68 / 100);
        };
        UpdateButtons();
        HandleCreated += (_, _) => StartBackend(args);
    }

    // ───────────────────────── util ─────────────────────────
    private static ListView MakeList() => new()
    {
        Dock = DockStyle.Fill, View = View.Details, FullRowSelect = true, GridLines = true, HideSelection = false,
        MultiSelect = false, Font = new Font("Consolas", 9.5f),
    };

    private static TextBox MakeText(bool readOnly) => new()
    {
        Dock = DockStyle.Fill, Multiline = true, ReadOnly = readOnly, ScrollBars = ScrollBars.Both, WordWrap = false,
        Font = new Font("Consolas", 9.5f), BackColor = Color.White,
    };

    private async Task Guard(Func<Task> act)
    {
        try { await act(); }
        catch (BackendException ex) { Log("erro: " + ex.Message); SetState("erro: " + ex.Message); }
        catch (Exception ex) { Log("erro: " + ex.Message); MessageBox.Show(this, ex.Message, "asmdbg", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
    }

    private void Log(string text)
    {
        _output.AppendText(text.Replace("\n", Environment.NewLine) + (text.EndsWith('\n') ? "" : Environment.NewLine));
    }

    private void SetState(string s) => _stateLabel.Text = s;

    private void UpdateButtons()
    {
        bool has = _backend != null && !_busy;
        _btnRun.Enabled = has && _program != null;
        _btnRebuild.Enabled = has && _root != null;
        _btnCont.Enabled = has && _stopped;
        _btnPause.Enabled = _busy;
        _btnStop.Enabled = _stopped || _busy;
        foreach (var b in new[] { _btnStep, _btnNext, _btnStepI, _btnNextI, _btnFinish }) b.Enabled = has && (_stopped || _program != null);
    }

    private static string Hex(long v) => "0x" + v.ToString("x16");

    private static long ToLong(JsonNode? n)
    {
        if (n == null) return 0;
        try { return n.GetValue<long>(); }
        catch (Exception) { return (long)n.GetValue<double>(); }
    }

    // ───────────────────────── backend ─────────────────────────
    private void StartBackend(string[] args)
    {
        try
        {
            _backend = new Backend();
            _backend.EventReceived += ev => BeginInvoke(() => OnEvent(ev));
            _backend.Log += line => BeginInvoke(() => Log("[python] " + line));
            Log($"backend: {_backend.PythonPath} (repo {_backend.RepoRoot})");
        }
        catch (Exception ex)
        {
            MessageBox.Show(this, "Não consegui iniciar o backend Python: " + ex.Message, "asmdbg");
            return;
        }
        string? target = null, line = null;
        for (int i = 0; i < args.Length; i++)
        {
            if (args[i] == "--line" && i + 1 < args.Length) line = args[++i];
            else target ??= args[i];
        }
        if (target != null)
        {
            BeginInvoke(async () =>
            {
                await Guard(() => OpenTarget(target));
                if (line != null)
                {
                    int k = line.LastIndexOf(':');
                    if (k > 1 && int.TryParse(line[(k + 1)..], out int n)) await Guard(() => OpenFile(line[..k], n, mark: true));
                }
            });
        }
    }

    private void OnEvent(JsonObject ev)
    {
        switch (ev["event"]?.GetValue<string>())
        {
            case "output":
                _output.AppendText((ev["text"]?.GetValue<string>() ?? "").Replace("\r\n", "\n").Replace("\n", Environment.NewLine));
                break;
            case "library":
            {
                string p = ev["path"]?.GetValue<string>() ?? "?";
                bool sys = p.Contains("\\windows\\", StringComparison.OrdinalIgnoreCase);
                var it = new ListViewItem([p, sys ? "sistema" : "fora do sistema (confira)"]);
                if (!sys) it.ForeColor = Color.DarkOrange;
                _libs.Items.Add(it);
                break;
            }
            case "running":
                SetState("executando…");
                break;
            case "log":
                Log(ev["text"]?.GetValue<string>() ?? "");
                break;
        }
    }

    // ───────────────────────── projeto ─────────────────────────
    private async Task OpenProjectDialog()
    {
        using var dlg = new FolderBrowserDialog { Description = "Pasta do projeto (a mesma aberta no CLion)", UseDescriptionForTitle = true };
        if (dlg.ShowDialog(this) == DialogResult.OK) await OpenTarget(dlg.SelectedPath);
    }

    private async Task OpenExeDialog()
    {
        using var dlg = new OpenFileDialog { Filter = "Executáveis (*.exe)|*.exe|Todos (*.*)|*.*", Title = "Executável a depurar" };
        if (dlg.ShowDialog(this) != DialogResult.OK) return;
        _program = dlg.FileName;
        if (_root != null) await Open(new { config = (string?)null, folder = _root, program = _program });
        else await Open(new { program = _program });
    }

    private async Task OpenTarget(string target)
    {
        if (Directory.Exists(target)) await Open(new { folder = target });
        else if (target.EndsWith(".toml", StringComparison.OrdinalIgnoreCase)) await Open(new { config = target });
        else await Open(new { program = target });
    }

    private async Task Open(object args)
    {
        if (_backend == null) return;
        SetState("abrindo…");
        var res = await _backend.Call("open", args) as JsonObject;
        if (res == null) return;
        _root = res["root"]?.GetValue<string>();
        _program = res["program"]?.GetValue<string>() ?? _program;
        foreach (var n in res["notes"]?.AsArray() ?? []) Log(n?.GetValue<string>() ?? "");
        Text = $"asmdbg — {(_root ?? _program ?? "")}";
        _files.Nodes.Clear();
        foreach (var page in _editors.Values) _editorTabs.TabPages.Remove(page.Page);
        _editors.Clear();
        _bpIds.Clear();
        var byDir = new Dictionary<string, TreeNode>(StringComparer.OrdinalIgnoreCase);
        foreach (var f in res["files"]?.AsArray() ?? [])
        {
            string path = f!.GetValue<string>();
            string dir = Path.GetDirectoryName(path) ?? "";
            string label = _root != null && dir.StartsWith(_root, StringComparison.OrdinalIgnoreCase) ? Path.GetRelativePath(_root, dir) : dir;
            if (!byDir.TryGetValue(dir, out var node))
            {
                node = new TreeNode(label == "." ? Path.GetFileName(_root ?? dir) : label);
                byDir[dir] = node;
                _files.Nodes.Add(node);
            }
            node.Nodes.Add(new TreeNode(Path.GetFileName(path)) { Tag = path });
        }
        _files.ExpandAll();
        _functions.Items.Clear();
        foreach (var fn in res["functions"]?.AsArray() ?? [])
        {
            string p = fn!["file"]!.GetValue<string>();
            int l = fn["line"]!.GetValue<int>();
            _functions.Items.Add(new ListViewItem([fn["name"]!.GetValue<string>(), $"{Path.GetFileName(p)}:{l}"]) { Tag = (p, l) });
        }
        SetState(_program != null ? "pronto" : "projeto aberto (escolha o executável)");
        _stopped = false;
        UpdateButtons();
        if (_root != null) await RunCheck();
        var first = res["files"]?.AsArray().FirstOrDefault()?.GetValue<string>();
        if (first != null) await OpenFile(first, 0);
    }

    private async Task RunCheck()
    {
        if (_backend == null) return;
        SetState("analisando…");
        var res = await _backend.Call("check") as JsonObject;
        _findings = res?["findings"]?.AsArray().Select(n => n!.AsObject()).ToList() ?? [];
        _findingsList.BeginUpdate();
        _findingsList.Items.Clear();
        foreach (var f in _findings)
        {
            string sev = f["severity"]!.GetValue<string>();
            var it = new ListViewItem([sev == "error" ? "erro" : "aviso", f["id"]!.GetValue<string>(),
                $"{f["location"]!["file"]!.GetValue<string>()}:{f["location"]!["line"]!.GetValue<int>()}",
                f["function"]?.GetValue<string>() ?? "", f["message"]!.GetValue<string>()]) { Tag = f };
            it.ForeColor = sev == "error" ? Color.Firebrick : Color.DarkOrange;
            _findingsList.Items.Add(it);
        }
        _findingsList.EndUpdate();
        int errors = _findings.Count(f => f["severity"]!.GetValue<string>() == "error");
        _tabFindings.Text = $"Achados do analisador ({_findings.Count}; {errors} erro{(errors == 1 ? "" : "s")})";
        foreach (var (path, ed) in _editors) ApplyFindings(path, ed.View);
        SetState("análise concluída");
    }

    private void ApplyFindings(string path, CodeView view)
    {
        view.Findings.Clear();
        foreach (var f in _findings)
        {
            if (!string.Equals(f["path"]?.GetValue<string>(), path, StringComparison.OrdinalIgnoreCase)) continue;
            int line = f["location"]!["line"]!.GetValue<int>();
            if (!view.Findings.TryGetValue(line, out var list)) view.Findings[line] = list = [];
            string text = $"{f["id"]}: {f["message"]}";
            var chain = f["chain"]?.AsArray();
            if (chain != null && chain.Count > 0) text += "\n   cadeia: " + string.Join(" → ", chain.Select(c => c!.GetValue<string>()));
            list.Add((f["severity"]!.GetValue<string>(), text));
        }
        view.Invalidate();
    }

    private void ShowFindingDetail()
    {
        if (_findingsList.SelectedItems.Count != 1 || _findingsList.SelectedItems[0].Tag is not JsonObject f) return;
        var lines = new List<string>
        {
            $"{f["id"]} — {f["title"]}",
            $"{f["location"]!["file"]}:{f["location"]!["line"]}  ({f["severity"]})",
            "",
            f["message"]!.GetValue<string>(),
        };
        if (f["function"] != null) lines.Add($"função: {f["function"]}");
        var chain = f["chain"]?.AsArray();
        if (chain != null && chain.Count > 0) lines.Add("cadeia: " + string.Join(" → ", chain.Select(c => c!.GetValue<string>())));
        if (f["origin"] is JsonObject o) lines.Add($"origem: {o["file"]}:{o["line"]} (call onde o desalinhamento entrou)");
        foreach (var r in f["related"]?.AsArray() ?? []) lines.Add($"relacionado: {r!["file"]}:{r["line"]}");
        _findingDetail.Text = string.Join(Environment.NewLine, lines);
    }

    private async Task JumpToFinding()
    {
        if (_findingsList.SelectedItems.Count != 1 || _findingsList.SelectedItems[0].Tag is not JsonObject f) return;
        await OpenFile(f["path"]!.GetValue<string>(), f["location"]!["line"]!.GetValue<int>(), mark: true);
    }

    // ───────────────────────── editores ─────────────────────────
    private async Task<CodeView?> OpenFile(string path, int line, bool mark = false)
    {
        if (_backend == null) return null;
        path = Path.GetFullPath(path);
        if (!_editors.TryGetValue(path, out var ed))
        {
            var res = await _backend.Call("source", new { path }) as JsonObject;
            if (res == null) return null;
            var view = new CodeView { Dock = DockStyle.Fill };
            view.SetText(path, res["text"]!.GetValue<string>(), res["code_lines"]!.AsArray().Select(n => n!.GetValue<int>()));
            view.BreakpointToggled += async l => await Guard(() => ToggleBreakpoint(view, l));
            view.WordActivated += async w => { _memAddr.Text = w; _bottomTabs.SelectedTab = _bottomTabs.TabPages[4]; await Guard(ReadMemory); };
            foreach (var ((p, l), _) in _bpIds) if (string.Equals(p, path, StringComparison.OrdinalIgnoreCase)) view.Breakpoints.Add(l);
            var page = new TabPage(Path.GetFileName(path)) { ToolTipText = path };
            view.ContentChanged += () => page.Text = Path.GetFileName(path) + " *";
            page.Controls.Add(view);
            _editorTabs.TabPages.Add(page);
            ed = (page, view);
            _editors[path] = ed;
            RememberFileState(path);
            ApplyFindings(path, view);
        }
        else if (FileChangedExternally(path))
        {
            var res = await _backend.Call("source", new { path }) as JsonObject;
            if (res != null)
            {
                string diskText = res["text"]!.GetValue<string>();
                if (!string.Equals(ed.View.SourceText, diskText, StringComparison.Ordinal))
                {
                    ed.View.SetText(path, diskText, res["code_lines"]!.AsArray().Select(n => n!.GetValue<int>()));
                    ApplyFindings(path, ed.View);
                }
                RememberFileState(path);
            }
        }
        _editorTabs.SelectedTab = ed.Page;
        if (line > 0)
        {
            if (mark) ed.View.MarkLine(line);
            else ed.View.ScrollTo(line);
        }
        return ed.View;
    }

    private async Task RefreshOpenFiles()
    {
        if (_backend == null) return;
        foreach (var (path, ed) in _editors.ToArray())
        {
            if (!FileChangedExternally(path)) continue;
            var res = await _backend.Call("source", new { path }) as JsonObject;
            if (res == null) continue;
            string diskText = res["text"]!.GetValue<string>();
            RememberFileState(path);
            if (string.Equals(ed.View.SourceText, diskText, StringComparison.Ordinal)) continue;
            ed.View.SetText(path, diskText, res["code_lines"]!.AsArray().Select(n => n!.GetValue<int>()));
            ApplyFindings(path, ed.View);
        }
    }

    private bool FileChangedExternally(string path)
    {
        if (!File.Exists(path)) return false;
        var info = new FileInfo(path);
        var state = (info.LastWriteTimeUtc.Ticks, info.Length);
        return !_fileStates.TryGetValue(path, out var previous) || previous != state;
    }

    private void RememberFileState(string path)
    {
        if (!File.Exists(path)) return;
        var info = new FileInfo(path);
        _fileStates[path] = (info.LastWriteTimeUtc.Ticks, info.Length);
    }

    private async Task SaveCurrentFile()
    {
        if (_editorTabs.SelectedTab?.Controls.OfType<CodeView>().FirstOrDefault() is not CodeView view || !view.IsDirty) return;
        File.WriteAllText(view.FilePath, view.SourceText);
        RememberFileState(view.FilePath);
        view.MarkSaved();
        _editorTabs.SelectedTab.Text = Path.GetFileName(view.FilePath);
        SetState("arquivo salvo; atualizando análise…");
        if (_root != null) await RunCheck();
        else SetState($"salvo: {view.FilePath}");
    }

    private async Task RebuildProject()
    {
        if (_root == null) return;
        if (_editorTabs.SelectedTab?.Controls.OfType<CodeView>().FirstOrDefault() is CodeView activeView && activeView.IsDirty)
            await SaveCurrentFile();
        var buildDirs = new List<string>();
        if (_program != null && Directory.Exists(Path.GetDirectoryName(_program)))
            buildDirs.Add(Path.GetDirectoryName(_program)!);
        buildDirs.AddRange(Directory.GetDirectories(_root, "cmake-build-*"));
        string? buildDir = buildDirs.Distinct(StringComparer.OrdinalIgnoreCase)
            .FirstOrDefault(d => File.Exists(Path.Combine(d, "CMakeCache.txt")));
        if (buildDir == null)
        {
            MessageBox.Show(this, "Não encontrei uma pasta de build CMake configurada (CMakeCache.txt). Abra/configure o projeto no CLion primeiro.",
                "Limpar e compilar", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }

        _busy = true;
        bool buildSucceeded = false;
        UpdateButtons();
        SetState("limpando e compilando…");
        Log($"[build] cmake --build {buildDir} --clean-first");
        try
        {
            string? cmake = FindCMakeExecutable();
            if (cmake == null)
                throw new FileNotFoundException("Não encontrei cmake.exe no PATH nem na instalação do CLion.");
            var start = new ProcessStartInfo(cmake)
            {
                WorkingDirectory = _root,
                UseShellExecute = false,
                RedirectStandardOutput = true,
                RedirectStandardError = true,
                CreateNoWindow = true,
            };
            start.ArgumentList.Add("--build");
            start.ArgumentList.Add(buildDir);
            start.ArgumentList.Add("--clean-first");
            using var process = Process.Start(start) ?? throw new InvalidOperationException("Não foi possível iniciar o CMake.");
            Task stdout = ForwardBuildOutput(process.StandardOutput, "[build] ");
            Task stderr = ForwardBuildOutput(process.StandardError, "[build] ");
            await process.WaitForExitAsync();
            await Task.WhenAll(stdout, stderr);
            if (process.ExitCode != 0)
            {
                SetState($"build falhou (código {process.ExitCode})");
                return;
            }
            if (_program == null || !File.Exists(_program))
            {
                string? exe = Directory.GetFiles(buildDir, "*.exe", SearchOption.TopDirectoryOnly)
                    .OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault();
                if (exe != null) _program = exe;
            }
            SetState("limpeza e compilação concluídas");
            Log("[build] concluído; iniciando aplicação…");
            buildSucceeded = true;
            UpdateButtons();
        }
        finally
        {
            _busy = false;
            UpdateButtons();
        }
        if (buildSucceeded) await Exec("run");
    }

    private async Task ForwardBuildOutput(StreamReader reader, string prefix)
    {
        while (await reader.ReadLineAsync() is { } line)
        {
            Log(prefix + line);
            SetState(line.Length > 70 ? "compilando… " + line[..70] : "compilando… " + line);
        }
    }

    private static string? FindCMakeExecutable()
    {
        var candidates = new List<string>();
        string? configured = Environment.GetEnvironmentVariable("CMAKE_EXECUTABLE");
        if (!string.IsNullOrWhiteSpace(configured)) candidates.Add(configured);

        foreach (string dir in (Environment.GetEnvironmentVariable("PATH") ?? "").Split(Path.PathSeparator, StringSplitOptions.RemoveEmptyEntries))
            candidates.Add(Path.Combine(Environment.ExpandEnvironmentVariables(dir.Trim().Trim('"')), "cmake.exe"));

        foreach (var hive in new[] { RegistryHive.CurrentUser, RegistryHive.LocalMachine })
        foreach (var view in new[] { RegistryView.Registry64, RegistryView.Registry32 })
        {
            try
            {
                using var root = RegistryKey.OpenBaseKey(hive, view);
                using var appPath = root.OpenSubKey(@"SOFTWARE\Microsoft\Windows\CurrentVersion\App Paths\cmake.exe");
                if (appPath?.GetValue(null) is string appExe) candidates.Add(appExe);
                using var uninstall = root.OpenSubKey(@"SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall");
                if (uninstall == null) continue;
                foreach (string subkeyName in uninstall.GetSubKeyNames())
                {
                    using var app = uninstall.OpenSubKey(subkeyName);
                    string display = app?.GetValue("DisplayName") as string ?? "";
                    if (!display.Contains("CLion", StringComparison.OrdinalIgnoreCase) &&
                        !display.Contains("CMake", StringComparison.OrdinalIgnoreCase)) continue;
                    if (app?.GetValue("InstallLocation") is string installDir && Directory.Exists(installDir))
                    {
                        candidates.AddRange(FindExecutables(Path.Combine(installDir, "bin"), "cmake.exe"));
                    }
                }
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Security.SecurityException)
            {
            }
        }
        return candidates.Select(Path.GetFullPath).FirstOrDefault(File.Exists);
    }

    private static IEnumerable<string> FindExecutables(string root, string name)
    {
        var pending = new Stack<string>();
        pending.Push(root);
        while (pending.Count > 0)
        {
            string dir = pending.Pop();
            IEnumerable<string> files;
            IEnumerable<string> subdirs;
            try
            {
                files = Directory.EnumerateFiles(dir, name, SearchOption.TopDirectoryOnly).ToArray();
                subdirs = Directory.EnumerateDirectories(dir).ToArray();
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or System.Security.SecurityException)
            {
                continue;
            }
            foreach (string file in files) yield return file;
            foreach (string subdir in subdirs) pending.Push(subdir);
        }
    }

    private async Task ToggleBreakpoint(CodeView view, int line)
    {
        if (_backend == null) return;
        var key = (view.FilePath, line);
        if (_bpIds.Remove(key, out var id))
        {
            await _backend.Call("break_del", new { id });
            view.Breakpoints.Remove(line);
        }
        else
        {
            var res = await _backend.Call("break_set", new { file = view.FilePath, line }) as JsonObject;
            _bpIds[key] = res!["id"]!.GetValue<string>();
            view.Breakpoints.Add(line);
        }
        view.Invalidate();
    }

    // ───────────────────────── execução ─────────────────────────
    private async Task Exec(string cmd)
    {
        if (_backend == null) return;
        if (cmd == "kill")
        {
            if (_busy) await _backend.Call("interrupt");
            await _backend.Call("kill");
            Stopped(null);
            SetState("processo encerrado");
            return;
        }
        _busy = true;
        _stopped = false;
        UpdateButtons();
        SetState(cmd == "run" ? "iniciando…" : "executando…");
        if (cmd == "run") { _libs.Items.Clear(); _explain.Clear(); }
        try
        {
            var res = await _backend.Call(cmd) as JsonObject;
            HandleStop(res);
        }
        finally
        {
            _busy = false;
            UpdateButtons();
        }
    }

    private async Task Pause()
    {
        if (_backend != null) await _backend.Call("interrupt");
    }

    private void HandleStop(JsonObject? res)
    {
        if (res == null) return;
        string reason = res["reason"]?.GetValue<string>() ?? "?";
        bool exited = res["exited"]?.GetValue<bool>() ?? false;
        if (exited)
        {
            Stopped(null);
            string sig = res["signal"]?.GetValue<string>() ?? "";
            SetState(reason == "exited-signalled" ? $"terminou por {sig}" : $"terminou (código {res["exit_code"]})");
            Log($"[asmdbg] programa terminou: {reason} {sig}");
            return;
        }
        _stopped = true;
        string what = reason switch
        {
            "breakpoint-hit" => "parado no breakpoint",
            "end-stepping-range" => "parado (passo)",
            "function-finished" => "saiu da função",
            "signal-received" => $"sinal {res["signal"]} ({res["meaning"]})",
            "watchpoint-trigger" => "watchpoint disparou",
            _ => "parado: " + reason,
        };
        SetState(what);
        if (res["state"] is JsonObject st) ShowState(st);
        if (res["explanation"] is JsonObject ex)
        {
            _explain.Text = ex["text"]!.GetValue<string>().Replace("\n", Environment.NewLine);
            _bottomTabs.SelectedTab = _tabExplain;
            _tabExplain.Text = "Explicação do crash ●";
        }
    }

    private void Stopped(JsonObject? _)
    {
        _stopped = false;
        foreach (var ed in _editors.Values) ed.View.SetCurrentLine(-1, false);
        _rspLabel.Text = "";
        UpdateButtons();
    }

    private async void ShowState(JsonObject st)
    {
        // registradores
        _registers.BeginUpdate();
        _registers.Items.Clear();
        foreach (var r in st["registers"]?.AsArray() ?? [])
        {
            string name = r!["name"]!.GetValue<string>();
            long v = ToLong(r["value"]);
            string extra = name == "rsp" ? $"mod 16 = {v & 15}" : name == "eflags" ? Flags(v) : v.ToString(CultureInfo.InvariantCulture);
            var it = new ListViewItem([name, Hex(v), extra]);
            if (r["changed"]?.GetValue<bool>() == true) { it.ForeColor = Color.Red; it.Font = new Font(_registers.Font, FontStyle.Bold); }
            if (name == "rsp") it.BackColor = Color.FromArgb(235, 245, 255);
            _registers.Items.Add(it);
        }
        _registers.EndUpdate();
        _xmm.BeginUpdate();
        _xmm.Items.Clear();
        foreach (var x in st["xmm"]?.AsArray() ?? [])
            _xmm.Items.Add(new ListViewItem([x!["name"]!.GetValue<string>(),
                string.Join("  ", x["floats"]!.AsArray().Select(f => f!.GetValue<double>().ToString("G7", CultureInfo.InvariantCulture)))]));
        _xmm.EndUpdate();
        long? rsp = st["rsp"] == null ? null : ToLong(st["rsp"]);
        if (rsp != null)
        {
            long m = rsp.Value & 15;
            _rspLabel.Text = $"RSP mod 16 = {m}";
            bool misaligned = st["misaligned"]?.GetValue<bool>() == true;
            _rspLabel.ForeColor = misaligned || (m != 0 && m != 8) ? Color.Red : SystemColors.ControlText;
        }
        // pilha de chamadas
        _frames.BeginUpdate();
        _frames.Items.Clear();
        foreach (var f in st["frames"]?.AsArray() ?? [])
        {
            var it = new ListViewItem([f!["level"]!.ToString(), f["func"]?.GetValue<string>() ?? "??", f["where"]?.GetValue<string>() ?? "",
                Hex(ToLong(f["addr"]))]);
            if (f["file"] != null && f["line"] != null) it.Tag = (f["file"]!.GetValue<string>(), f["line"]!.GetValue<int>());
            _frames.Items.Add(it);
        }
        _frames.EndUpdate();
        // disassembly
        _disasm.BeginUpdate();
        _disasm.Items.Clear();
        foreach (var d in st["disassembly"]?.AsArray() ?? [])
        {
            bool cur = d!["current"]?.GetValue<bool>() == true;
            var it = new ListViewItem([cur ? "▶" : "", Hex(ToLong(d["addr"])), d["text"]!.GetValue<string>(), d["src"]?.GetValue<string>() ?? ""]);
            if (cur) it.BackColor = Color.FromArgb(255, 241, 168);
            _disasm.Items.Add(it);
        }
        _disasm.EndUpdate();
        // pilha em memoria
        _stack.BeginUpdate();
        _stack.Items.Clear();
        foreach (var q in st["stack"]?.AsArray() ?? [])
        {
            long a = ToLong(q!["addr"]);
            bool al = q["aligned16"]?.GetValue<bool>() == true;
            var it = new ListViewItem([Hex(a), Hex(ToLong(q["value"])), $"+{a - (rsp ?? a)}", al ? "16 ✓" : "",
                q["frame"]?.GetValue<string>() ?? "", q["note"]?.GetValue<string>() ?? ""]);
            if (!string.IsNullOrEmpty(q["note"]?.GetValue<string>())) it.ForeColor = Color.DarkBlue;
            if (al) it.BackColor = Color.FromArgb(240, 250, 240);
            _stack.Items.Add(it);
        }
        _stack.EndUpdate();
        // linha atual
        foreach (var ed in _editors.Values) ed.View.SetCurrentLine(-1, false);
        if (st["location"] is JsonObject loc && loc["file"] != null)
        {
            string file = loc["file"]!.GetValue<string>();
            int line = loc["line"]!.GetValue<int>();
            _locLabel.Text = $"{Path.GetFileName(file)}:{line}" + (loc["text"] != null ? $"   {loc["text"]}" : "");
            if (File.Exists(file))
            {
                try
                {
                    var view = await OpenFile(file, 0);
                    view?.SetCurrentLine(line);
                }
                catch (Exception ex) { Log("erro: " + ex.Message); }
            }
        }
        else _locLabel.Text = st["pc"] != null ? Hex(ToLong(st["pc"])) : "";
    }

    private static string Flags(long v)
    {
        var parts = new List<string>();
        if ((v & 1) != 0) parts.Add("CF");
        if ((v & 0x40) != 0) parts.Add("ZF");
        if ((v & 0x80) != 0) parts.Add("SF");
        if ((v & 0x800) != 0) parts.Add("OF");
        if ((v & 0x4) != 0) parts.Add("PF");
        return string.Join(" ", parts);
    }

    // ───────────────────────── extras ─────────────────────────
    private async Task ReadMemory()
    {
        if (_backend == null || string.IsNullOrWhiteSpace(_memAddr.Text)) return;
        string q = _memAddr.Text.Trim();
        var lines = new List<string>();
        JsonObject? res;
        bool isAddr = q.StartsWith("0x", StringComparison.OrdinalIgnoreCase) || q.StartsWith('$') || q.StartsWith('*');
        if (!isAddr)
        {
            try
            {
                string name = q, struc = "";
                int at = q.IndexOf('@');
                if (at > 0) { name = q[..at]; struc = q[(at + 1)..]; }
                res = await _backend.Call("symbol", new { name, struc }) as JsonObject;
                lines.Add($"{name} @ {Hex(ToLong(res!["addr"]))}  tamanho {res["size"]} bytes, elemento {res["unit"]} ({res["kind"]})");
                foreach (var item in res["items"]!.AsArray().Take(128))
                    lines.Add($"  +{item!["offset"],-5} {item["label"]?.GetValue<string>() ?? "",-24} {item["value"]}");
                lines.Add("");
                lines.AddRange(HexDump(ToLong(res["addr"]), res["hex"]!.GetValue<string>()));
                _memory.Text = string.Join(Environment.NewLine, lines);
                return;
            }
            catch (BackendException) { }
        }
        string expr = q.StartsWith("0x", StringComparison.OrdinalIgnoreCase) ? q : $"(unsigned long long)({q.TrimStart('*')})";
        var ev = await _backend.Call("evaluate", new { expr }) as JsonObject;
        string val = ev?["value"]?.GetValue<string>() ?? "0";
        long addr = long.Parse(val.Split(' ')[0].Replace("0x", ""), val.StartsWith("0x") ? NumberStyles.HexNumber : NumberStyles.Integer);
        res = await _backend.Call("memory", new { addr, size = 256 }) as JsonObject;
        _memory.Text = string.Join(Environment.NewLine, HexDump(addr, res!["hex"]!.GetValue<string>()));
    }

    private static IEnumerable<string> HexDump(long addr, string hex)
    {
        var bytes = Convert.FromHexString(hex);
        for (int k = 0; k < bytes.Length; k += 16)
        {
            var row = bytes.Skip(k).Take(16).ToArray();
            string h = string.Join(" ", row.Select(b => b.ToString("x2")));
            string a = new(row.Select(b => b >= 32 && b < 127 ? (char)b : '.').ToArray());
            yield return $"{Hex(addr + k)}  {h,-47}  {a}";
        }
    }

    private async Task WatchSymbol()
    {
        if (_backend == null || string.IsNullOrWhiteSpace(_memAddr.Text)) return;
        string q = _memAddr.Text.Trim();
        string? field = null;
        int dot = q.IndexOf(':');
        if (dot > 0) { field = q[(dot + 1)..]; q = q[..dot]; }
        var res = await _backend.Call("watch", new { symbol = q, field }) as JsonObject;
        Log($"watchpoint {res?["number"]}: {res?["expr"]}");
    }

    private async Task ConsoleCommand()
    {
        if (_backend == null) return;
        string cmd = _consoleInput.Text;
        _consoleInput.Clear();
        _console.AppendText("(gdb) " + cmd + Environment.NewLine);
        var res = await _backend.Call("console", new { command = cmd }) as JsonObject;
        _console.AppendText((res?["text"]?.GetValue<string>() ?? "").Replace("\n", Environment.NewLine));
    }

    private async Task RunAlignCheck()
    {
        if (_backend == null) return;
        _busy = true;
        UpdateButtons();
        SetState("verificando alinhamento em runtime…");
        try
        {
            var res = await _backend.Call("align_check") as JsonObject;
            _align.Items.Clear();
            foreach (var v in res?["violations"]?.AsArray() ?? [])
            {
                string kind = v!["kind"]!.GetValue<string>() == "entry" ? "entrada" : "call";
                string dest = v["target"]?.GetValue<string>() ?? "";
                string chain = string.Join(" ← ", v["chain"]!.AsArray().Select(c => c!.GetValue<string>()));
                var it = new ListViewItem([kind, $"{v["file"]}:{v["line"]}", v["func"]!.GetValue<string>(), v["rsp_mod16"]!.ToString(),
                    (dest.Length > 0 ? dest + "   " : "") + chain]) { Tag = (v["path"]!.GetValue<string>(), v["line"]!.GetValue<int>()) };
                it.ForeColor = Color.Firebrick;
                _align.Items.Add(it);
            }
            Log(res?["report"]?.GetValue<string>() ?? "");
            _bottomTabs.SelectedIndex = _bottomTabs.TabPages.Count - 1;
            HandleStop(res);
        }
        finally
        {
            _busy = false;
            UpdateButtons();
        }
    }

    private async Task AttachDialog()
    {
        if (_backend == null) return;
        string? pid = Prompt("Anexar a processo", "PID do processo:");
        if (pid == null || !int.TryParse(pid, out int n)) return;
        var res = await _backend.Call("attach", new { pid = n }) as JsonObject;
        HandleStop(res);
        UpdateButtons();
    }

    private string? Prompt(string title, string label)
    {
        using var f = new Form { Text = title, Width = 340, Height = 140, FormBorderStyle = FormBorderStyle.FixedDialog, StartPosition = FormStartPosition.CenterParent, MinimizeBox = false, MaximizeBox = false };
        var tb = new TextBox { Left = 12, Top = 32, Width = 300 };
        var ok = new Button { Text = "OK", Left = 156, Top = 62, DialogResult = DialogResult.OK };
        var cancel = new Button { Text = "Cancelar", Left = 237, Top = 62, DialogResult = DialogResult.Cancel };
        f.Controls.AddRange([new Label { Text = label, Left = 12, Top = 10, AutoSize = true }, tb, ok, cancel]);
        f.AcceptButton = ok;
        f.CancelButton = cancel;
        return f.ShowDialog(this) == DialogResult.OK ? tb.Text : null;
    }

    private Task OpenInClion()
    {
        if (_editorTabs.SelectedTab?.Controls.OfType<CodeView>().FirstOrDefault() is not CodeView view) return Task.CompletedTask;
        int line = view.CurrentLine > 0 ? view.CurrentLine : Math.Max(1, view.MarkedLine);
        var exe = FindClion();
        if (exe == null) { MessageBox.Show(this, "CLion não encontrado em Program Files\\JetBrains.", "asmdbg"); return Task.CompletedTask; }
        Process.Start(new ProcessStartInfo(exe, $"--line {line} \"{view.FilePath}\"") { UseShellExecute = false });
        return Task.CompletedTask;
    }

    private static string? FindClion()
    {
        string pf = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        var jb = Path.Combine(pf, "JetBrains");
        if (!Directory.Exists(jb)) return null;
        return Directory.GetDirectories(jb, "CLion*").OrderDescending()
            .Select(d => Path.Combine(d, "bin", "clion64.exe")).FirstOrDefault(File.Exists);
    }

    protected override async void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        Func<Task>? act = e.KeyCode switch
        {
            Keys.S when e.Control => SaveCurrentFile,
            Keys.F5 when e.Shift => () => Exec("kill"),
            Keys.F5 => () => Exec(_stopped ? "cont" : "run"),
            Keys.F10 => () => Exec("next"),
            Keys.F11 when e.Shift => () => Exec("finish"),
            Keys.F11 => () => Exec("step"),
            Keys.F7 => () => Exec("stepi"),
            Keys.F8 => () => Exec("nexti"),
            Keys.O when e.Control => OpenProjectDialog,
            _ => null,
        };
        if (act != null && !_busy)
        {
            e.Handled = true;
            await Guard(act);
        }
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        _backend?.Dispose();
        base.OnFormClosing(e);
    }
}
