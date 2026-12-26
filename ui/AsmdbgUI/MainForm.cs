using System.Diagnostics;
using System.Globalization;
using System.Text.RegularExpressions;
using Microsoft.Win32;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

public sealed partial class MainForm : Form
{
    private Backend? _backend;
    private string? _root;
    private string? _program;
    private bool _busy;
    private bool _stopped;
    private RunState _run = RunState.None;
    private int _steps;
    private readonly Dictionary<string, (TabItem Page, CodeView View)> _editors = new(StringComparer.OrdinalIgnoreCase);
    // arquivos sendo carregados (duplo clique = dois OpenFile seguidos; o segundo espera o primeiro)
    private readonly Dictionary<string, Task> _opening = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<string, (long Ticks, long Length)> _fileStates = new(StringComparer.OrdinalIgnoreCase);
    private readonly Dictionary<(string, int), string> _bpIds = new();
    private List<JsonObject> _findings = [];
    private readonly List<(string Name, string Path, int Line)> _functionList = [];
    private string? _curFile;
    private int _curLine;
    private long? _prevEflags;
    private readonly Dictionary<string, double[]> _prevXmm = [];
    private BootOverlay? _boot;
    private string _backendStatus = "não iniciado";

    // moldura (direcao E · Outrun+Vetor)
    private readonly TopBar _top = new();
    private readonly StatusView _statusView = new();
    private readonly Toast _toast = new();
    private readonly ShellLayout _shell;
    private readonly Pane _paneSide = new() { Header = false }, _paneCode = new() { Title = "Código" }, _paneRegs = new() { Title = "Registradores", Note = "mudou = destaque" };
    private readonly Pane _paneFrames = new() { Title = "Pilha de chamadas", Note = "atravessa asm" }, _paneStack = new() { Title = "Pilha · RSP" }, _paneBottom = new() { Header = false };

    // conteudo
    private readonly FileTree _files = new() { Dock = DockStyle.Fill };
    private readonly ProjectTree _project = new() { Dock = DockStyle.Fill };
    private NeonTabs _leftTabs = null!;
    private TabItem _tabProject = null!;
    private readonly NeonGrid _functions = new() { Dock = DockStyle.Fill };
    private readonly NeonTabs _editorTabs = new() { Dock = DockStyle.Fill };
    private readonly RegisterView _registers = new() { Dock = DockStyle.Fill };
    private readonly NeonGrid _frames = new() { Dock = DockStyle.Fill };
    private readonly StackTower _tower = new() { Dock = DockStyle.Fill };
    private readonly NeonGrid _findingsList = new();
    private readonly DocView _findingDetail = new();
    private readonly TextBox _output = MakeText(readOnly: true);
    private readonly NeonGrid _disasm = new();
    private readonly NeonGrid _stack = new();
    private readonly TextBox _memAddr = new() { Width = 300 };
    private readonly TextBox _memory = MakeText(readOnly: true);
    private readonly TextBox _console = MakeText(readOnly: true);
    private readonly TextBox _consoleInput = new();
    private readonly NeonGrid _libs = new();
    private readonly VariablesPanel _vars;
    private readonly DocView _explain = new();
    private readonly NeonGrid _align = new();
    private readonly NeonTabs _bottomTabs = new() { Dock = DockStyle.Fill };
    private readonly TabItem _tabOutput, _tabFindings, _tabExplain, _tabMemory, _tabAlign, _tabSearch, _tabErrors;
    private readonly NeonGrid _errors = new();
    private readonly List<string> _buildLines = [];
    private List<BuildDiag> _buildDiags = [];
    private readonly FindBar _findBar;
    private readonly TextBox _searchBox = new();
    private readonly NeonButton _searchCase = new("", "Aa");
    private readonly NeonGrid _searchResults = new();
    private readonly Label _searchInfo = new() { AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall };
    private readonly List<string> _projectFiles = [];
    private readonly DocsPanel _docs;
    private TabItem? _docsPage;
    private readonly ToolsPanel _tools;
    private TabItem? _toolsPage;
    private readonly StartPanel _start = new();
    private TabItem? _startPage;

    private sealed record SearchHit(string Path, int Line, int Col, int Length, int VisualCol, int VisualLength);
    private readonly BarButton _btnBuildType;
    private string _buildType = "Debug";
    private readonly BarButton _btnRun, _btnRestart, _btnPause, _btnStop, _btnStep, _btnNext, _btnStepI, _btnNextI, _btnFinish, _btnRebuild, _btnBack, _btnBackCont;
    private readonly BarButton _btnRecord, _btnFocus, _btnDos, _btnMenu;

    public MainForm(string[] args)
    {
        Text = "asmdbg — depurador NASM + C";
        StartPosition = FormStartPosition.CenterScreen;
        var area = Screen.PrimaryScreen?.WorkingArea ?? new Rectangle(0, 0, 1400, 900);
        Size = new Size((int)(area.Width * 0.9), (int)(area.Height * 0.88));
        WindowState = FormWindowState.Maximized;
        KeyPreview = true;
        using (var ico = typeof(MainForm).Assembly.GetManifestResourceStream("asmdbg.ico"))
            Icon = ico != null ? new Icon(ico) : SystemIcons.Application;
        AskUnsaved = (text, title) => MessageBox.Show(this, text, title, MessageBoxButtons.YesNoCancel, MessageBoxIcon.Question);
        AskTrust = AskTrustDialog;
        AskAddress = (label, value) => Prompt("Navegador", label, value, width: 520);
        _statusView.ServerClicked += ShowLanguageServers;
        BackColor = Theme.Bg;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        Activated += async (_, _) => { _project.RefreshFromDisk(); _servers?.ReloadSuppressions(); await Guard(RefreshOpenFiles); };
        Resize += (_, _) => Theme.SetPaused(WindowState == FormWindowState.Minimized);

        // barra superior: grupos por tarefa; pri = quanto o rotulo resiste a falta de espaco, over = ordem de ida para o ⋯
        BarButton B(BarIcon icon, string label, string tip, Func<Task> act, string kbd = "", int pri = 1, int over = 0,
            string[]? others = null, BarButton?[]? menu = null) =>
            new(icon, label, tip, act, kbd, pri, over) { OtherLabels = others ?? [], Menu = menu ?? [] };
        _btnMenu = B(BarIcon.Menu, "Menu", "Menu: tela inicial (projetos recentes), Configurações e Sobre o asmdbg", () => ShowHomeMenu(_btnMenu!), "", 1);
        _btnFocus = B(BarIcon.Focus, "Foco", FocusTip, () => { SetFocusMode(!_shell!.FocusMode); return Task.CompletedTask; }, "", 1);
        var newProj = B(BarIcon.NewProject, "Novo", "Novo projeto (asm, C + asm ou só C) com CMake pronto para Windows e/ou Linux (Ctrl+N)", NewProject, "", 2, 7);
        var openExe = B(BarIcon.Executable, "Executável", "Escolher o executável a depurar", OpenExeDialog, "", 1);
        var attach = B(BarIcon.Attach, "Anexar", "Anexar a um processo em execução (PID)", AttachDialog, "", 1);
        var openEditor = B(BarIcon.Editor, OpenEditorText, "Abre qualquer pasta no Modo Editor: " + EditorModeHint + " (Ctrl+Shift+O)", OpenEditorDialog, "^⇧O", 1);
        var open = B(BarIcon.Open, "Projeto", "Abrir projeto: pasta (CMake) ou asmdbg.toml (Ctrl+O)", OpenProjectDialog, "", 4, menu: [openEditor, null, openExe, attach]);
        var alignBtn = B(BarIcon.Align, "Alinhamento", "Verificar alinhamento: executa com breakpoints silenciosos conferindo RSP mod 16 em cada função e call externo", RunAlignCheck, "", 1);
        var check = B(BarIcon.Analyze, "Analisar", "Rodar o analisador estático (asmdbg check)", RunCheck, "", 5, 11, menu: [alignBtn]);
        var save = B(BarIcon.Save, "Salvar", "Salvar arquivo atual (Ctrl+S)", SaveCurrentFile, "", 1, 9);
        _btnRebuild = B(BarIcon.Build, "Compilar", "Limpar e compilar: apaga a pasta de build do projeto (cmake-build-…), configura e compila tudo de novo", RebuildProject, "", 3, 10);
        var runNoDbg = B(BarIcon.RunNoDebug, "Sem depurar", "Executar sem o depurador, no console do programa (Ctrl+F5); compila antes o que mudou", RunNoDebug, "^F5", 1);
        var runCfg = B(BarIcon.RunSettings, "Execução", "Argumentos e pasta de trabalho do programa", RunSettings, "", 1);
        _btnRun = B(BarIcon.Run, "Executar", "Executar (compila antes o que mudou) / continuar (F5)", () => _stopped ? Exec("cont") : RunWithBuild(), "F5", 9, others: ["Continuar", "Executar"], menu: [runNoDbg, null, runCfg]);
        var recordOpts = B(BarIcon.RunSettings, "Opções do Gravar", RecordOptionsTip, RecordOptions, "", 1);
        var timeFlowBtn = B(BarIcon.TimeFlow, "TimeFlow", "Abre o TimeFlow com a última gravação desta sessão (ou vazio, para abrir um arquivo .tflow)", OpenTimeFlow, "", 1);
        _btnRecord = B(BarIcon.Record, "Gravar", RecordTip, RecordFlow, "F6", 7, menu: [recordOpts, timeFlowBtn]);
        _btnBuildType = B(BarIcon.BuildType, "Debug", "Configuração do build: Debug ou Release (clique alterna; pasta de build própria de cada uma)", ToggleBuildType, "", 6, 10, others: ["Release", "Debug"]);
        _btnRestart = B(BarIcon.Restart, "Reiniciar", "Compilar o que mudou e iniciar do começo", RunWithBuild, "", 4);
        _btnPause = B(BarIcon.Pause, "Pausar", "Interromper o programa", Pause, "", 4);
        _btnStop = B(BarIcon.Stop, "Parar", "Encerrar o processo (Shift+F5)", () => Exec("kill"), "", 4);
        _btnStep = B(BarIcon.StepInto, "Entrar", "Step into (F11)", () => Exec("step"), "F11", 8);
        _btnNext = B(BarIcon.StepOver, "Passar", "Step over (F10)", () => Exec("next"), "F10", 8);
        _btnFinish = B(BarIcon.StepOut, "Sair", "Sair da função / step out (Shift+F11)", () => Exec("finish"), "⇧F11", 8);
        _btnStepI = B(BarIcon.InstructionInto, "Instr", "Uma instrução, entrando em calls (F7)", () => Exec("stepi"), "F7", 2, 12);
        _btnNextI = B(BarIcon.InstructionOver, "Instr →", "Uma instrução, sem entrar em calls (F8)", () => Exec("nexti"), "F8", 1, 12);
        _btnBack = B(BarIcon.Back, "Voltar", "Voltar no tempo uma linha (programas DOS: o emulador guarda as últimas instruções) (Shift+F10); Shift+F7 volta uma instrução", () => Back("line"), "⇧F10", 3, 13);
        _btnBackCont = B(BarIcon.BackTo, "Voltar até", "Voltar até o breakpoint anterior ou até a instrução que escreveu por último num watchpoint (programas DOS) (Ctrl+Shift+F5)", () => Back("cont"), "", 1, 13);
        var regMap = B(BarIcon.Registers, "Registradores", "Mapa interativo dos registradores x86-64: aliases, larguras, bits, ABI e o valor atual de cada um", OpenRegisterMap, "", 1, 6);
        _btnDos = B(BarIcon.DosScreen, "Tela DOS", "Tela e teclado do programa DOS (.COM) no emulador do asmdbg", () => { ShowDosScreen(); return Task.CompletedTask; }, "", 2, 5);
        var toolsBtn = B(BarIcon.Tools, "Ferramentas", "Ferramentas de build e depuração do asmdbg (baixadas uma vez): o que foi achado e o que falta", OpenTools, "", 1, 4);
        var docsBtn = B(BarIcon.Docs, "Docs", "Documentação offline (NASM, C, SDL3 e Win32); F1 numa palavra do editor abre a página dela", () => OpenDocs(null), "F1", 2, 8);
        _btnBrowserPage = B(BarIcon.Browser, "Abrir este .html", "Abre no navegador o arquivo do editor, mesmo com um endereço definido", OpenPageInBrowser);
        var browserAddress = B(BarIcon.RunSettings, "Endereço do projeto…", "Endereço que o botão Navegador abre nesta pasta", EditBrowserAddress);
        _btnBrowser = B(BarIcon.Browser, "Navegador", BrowserTip, OpenBrowser, "^F5", 5, 10, menu: [_btnBrowserPage, null, browserAddress]);
        _btnBrowser.Visible = false; // so no Modo Editor (ApplyMode)
        _top.SetGroups([
            [_btnMenu, _btnFocus],
            [newProj, open, save],
            [_btnBrowser],
            [_btnRebuild, _btnBuildType, check],
            [_btnRun, _btnRestart, _btnPause, _btnStop],
            [_btnStep, _btnNext, _btnFinish, _btnStepI, _btnNextI, _btnBack, _btnBackCont],
            [_btnRecord],
            [regMap, _btnDos, toolsBtn, docsBtn],
        ]);
        _projectButtons = [openExe, attach, _btnRebuild, _btnBuildType, check, _btnRun, _btnRestart, _btnPause, _btnStop,
            _btnStep, _btnNext, _btnFinish, _btnStepI, _btnNextI, _btnRecord, regMap, toolsBtn];
        _top.ButtonClicked += async b => await Guard(b.Action);

        // esquerda: arquivos | funcoes
        var leftTabs = _leftTabs = new NeonTabs { Dock = DockStyle.Fill, TabPadding = 6 };
        leftTabs.Add("Arquivos", _files).Tip = "Código do projeto (.asm, .inc, .c); clique direito: renomear, excluir…";
        _functions.AddColumn("Função", 150, flex: true);
        _functions.AddColumn("Linha", 110);
        leftTabs.Add("Funções", _functions);
        _tabProject = leftTabs.Add("Projeto", _project);
        _tabProject.Tip = "Todas as pastas e arquivos do projeto; clique direito: novo arquivo/pasta, renomear (F2), excluir (Del)…";
        _paneSide.Controls.Add(leftTabs);
        WireProjectTree();
        _files.FileActivated += async p => await Guard(() => OpenFile(p, 0));
        _functions.ItemActivate += async (_, _) =>
        {
            if (_functions.SelectedRow?.Tag is (string p, int l)) await Guard(() => OpenFile(p, l));
        };

        // centro: editores (com a barra de busca do arquivo em cima)
        _findBar = new FindBar(() => CurrentView) { Dock = DockStyle.Top };
        _paneCode.Controls.Add(_editorTabs);
        _paneCode.Controls.Add(_findBar);
        _editorTabs.SelectedChanged += UpdateCodeHeader;
        _editorTabs.SelectedChanged += _findBar.Retarget;
        _editorTabs.Closable = true;
        _editorTabs.CloseRequested += async pages => await Guard(() => CloseEditors(pages));
        _docs = new DocsPanel(() => _backend == null ? null : (cmd, a) => _backend.Call(cmd, a));
        _docs.Status += SetState;
        _docs.InstallRequested += InstallDocs;
        _tools = new ToolsPanel(() => _backend == null ? null : (cmd, a) => _backend.Call(cmd, a));
        _tools.Status += SetState;
        _tools.InstallRequested += async () => await InstallTools(IsComProject ? "nasm" : null);

        // direita: registradores em blocos; pilha de chamadas; torre RSP
        _paneRegs.Controls.Add(_registers);
        _frames.AddColumn("#", 28);
        _frames.AddColumn("Função", 120, flex: true);
        _frames.AddColumn("Onde", 108);
        _frames.AddColumn("Endereço", 120);
        _frames.ItemActivate += async (_, _) =>
        {
            if (_frames.SelectedRow?.Tag is (string p, int l)) await Guard(() => OpenFile(p, l, mark: true));
        };
        _paneFrames.Controls.Add(_frames);
        _paneStack.Controls.Add(_tower);

        // baixo: abas
        // ordenar: clique no cabecalho (de novo inverte); sem clique fica a ordem do analisador
        static JsonObject F(GridRow r) => (JsonObject)r.Tag!;
        static string Loc(GridRow r, string k) => F(r)["location"]?[k]?.ToString() ?? "";
        _findingsList.AddColumn("Sev.", 66, sort: (a, b) => NeonGrid.SeverityRank(a.Severity).CompareTo(NeonGrid.SeverityRank(b.Severity)));
        _findingsList.AddColumn("ID", 82, sort: (a, b) => string.CompareOrdinal(a.Cells[1], b.Cells[1]));
        _findingsList.AddColumn("Arquivo:linha", 200, sort: (a, b) =>
        {
            int c = string.Compare(Loc(a, "file"), Loc(b, "file"), StringComparison.OrdinalIgnoreCase);
            return c != 0 ? c : (F(a)["location"]?["line"]?.GetValue<int>() ?? 0).CompareTo(F(b)["location"]?["line"]?.GetValue<int>() ?? 0);
        });
        _findingsList.AddColumn("Função", 140, sort: (a, b) => string.Compare(a.Cells[3], b.Cells[3], StringComparison.OrdinalIgnoreCase));
        _findingsList.AddColumn("Mensagem", 300, flex: true, sort: (a, b) => string.Compare(a.Cells[4], b.Cells[4], StringComparison.OrdinalIgnoreCase));
        _findingsList.SelectedIndexChanged += (_, _) => ShowFindingDetail();
        _findingsList.ItemActivate += async (_, _) => await Guard(JumpToFinding);
        WireFindingsMenu();
        _tabFindings = _bottomTabs.Add("Achados", BuildFindingsTab());
        _vars = new VariablesPanel(() => _backend == null ? null : (cmd, a) => _backend.Call(cmd, a));
        _vars.Failed += ex => Log("[asmdbg] variáveis: " + ex.Message);
        _vars.ShowInMemory += async (expr, _) =>
        {
            _memAddr.Text = expr;
            _bottomTabs.Select(_tabMemory!);   // criada mais abaixo; o clique so vem depois
            await Guard(ReadMemory);
        };
        _bottomTabs.Add("Variáveis", _vars).Tip = VariablesPanel.Tip;
        // o frame escolhido na pilha de chamadas decide de quem sao as variaveis
        _frames.SelectedIndexChanged += async (_, _) =>
        {
            if (_stopped && !IsComProject && _frames.SelectedRow is { } row && int.TryParse(row.Cells[0], out int level))
                await Guard(() => _vars.Load(level));
        };
        _tabOutput = _bottomTabs.Add("Saída", Padded(_output));
        _errors.AddColumn("Tipo", 90);
        _errors.AddColumn("Arquivo:linha", 260);
        _errors.AddColumn("Mensagem", 500, flex: true);
        _errors.ItemActivate += async (_, _) => await Guard(JumpToBuildError);
        _tabErrors = _bottomTabs.Add("Erros", _errors);
        _tabErrors.Tip = BuildErrorsTip;
        _terminals = BuildTerminals();
        _tabTerminal = _bottomTabs.Add("Terminal", _terminals);
        _tabTerminal.Tip = "Terminais na pasta do projeto (Ctrl+' vai e volta; Ctrl+Shift+' abre outro)";
        _bottomTabs.SelectedChanged += () => { if (_bottomTabs.Selected == _tabTerminal) _terminals.Activate(); };
        _disasm.AddColumn("", 24);
        _disasm.AddColumn("Endereço", 140);
        _disasm.AddColumn("Instrução", 360, flex: true);
        _disasm.AddColumn("Fonte", 170);
        _disasm.Painter = PaintAsmCell;
        _bottomTabs.Add("Disassembly", _disasm);
        _stack.AddColumn("Endereço", 150);
        _stack.AddColumn("Valor", 170);
        _stack.AddColumn("RSP+", 64);
        _stack.AddColumn("Alinh.", 70);
        _stack.AddColumn("Frame", 170);
        _stack.AddColumn("Observação", 300, flex: true);
        _bottomTabs.Add("Pilha (memória)", _stack);
        _tabMemory = _bottomTabs.Add("Memória", BuildMemoryTab());
        _tabDos = _bottomTabs.Add("DOS", BuildDosDebugTab());
        _tabDos.Tip = "Programas DOS: histórico de instruções (voltar no tempo), watchpoints de escrita/leitura e breakpoints de interrupção";
        _bottomTabs.Add("Console gdb", BuildConsoleTab());
        _tabSearch = _bottomTabs.Add("Busca", BuildSearchTab());
        _tabSearch.Tip = "Buscar no projeto (Ctrl+Shift+F); Enter ou duplo clique no resultado abre o arquivo";
        _libs.AddColumn("DLL / biblioteca carregada", 600, flex: true);
        _libs.AddColumn("Origem", 230);
        _bottomTabs.Add("DLLs", _libs);
        _tabExplain = _bottomTabs.Add("Explicação do crash", _explain);
        _explain.SetBlocks([new DocBlock("Nenhum crash nesta sessão. Quando o programa quebrar, a explicação (instrução que falhou, alinhamento, origem do ponteiro e achados estáticos da cadeia) aparece aqui.", Theme.Ui, Theme.Mut)]);
        _align.AddColumn("Tipo", 80);
        _align.AddColumn("Arquivo:linha", 170);
        _align.AddColumn("Função", 150);
        _align.AddColumn("RSP mod 16", 100);
        _align.AddColumn("Destino / pilha", 300, flex: true);
        _align.ItemActivate += async (_, _) =>
        {
            if (_align.SelectedRow?.Tag is (string p, int l)) await Guard(() => OpenFile(p, l, mark: true));
        };
        _tabAlign = _bottomTabs.Add("Alinhamento", _align);
        _tabAlign.Tip = "Alinhamento (runtime): violações de RSP mod 16 achadas executando o programa";
        _paneBottom.Controls.Add(_bottomTabs);
        (_leftItems, _bottomItems) = ([.. _leftTabs.Items], [.. _bottomTabs.Items]);

        // montagem
        _shell = new ShellLayout(_top, _statusView, _paneSide, _paneCode, _paneRegs, _paneFrames, _paneStack, _paneBottom) { Dock = DockStyle.Fill };
        _shell.Controls.Add(_toast);
        _toast.BringToFront();
        Controls.Add(_shell);
        _statusView.Set(state: "sem projeto");
        _start.OpenRequested += async p =>
        {
            if (!Directory.Exists(p) && !File.Exists(p))
            {
                if (MessageBox.Show(this, $"{p}\nnão existe mais. Tirar da lista?", "Projetos recentes", MessageBoxButtons.YesNo) == DialogResult.Yes)
                { Theme.RemoveRecentProject(p); _start.Reload(); }
                return;
            }
            await Guard(() => Theme.IsEditorFolder(p) ? OpenInEditorMode(p) : OpenTarget(p));
        };
        _start.NewRequested += () => Guard(NewProject);
        _start.BrowseRequested += () => Guard(OpenProjectDialog);
        _start.EditorRequested += () => Guard(OpenEditorDialog);
        if (args.Length == 0) _startPage = _editorTabs.Add("Início", _start);
        SetRun(RunState.None);
        UpdateButtons();
        HandleCreated += (_, _) => { Theme.TitleBar(this); StartBackend(args); };
        Shown += (_, _) => ShowBoot(args);
    }

    // ───────────────────────── util ─────────────────────────
    private static TextBox MakeText(bool readOnly)
    {
        var t = new TextBox
        {
            Dock = DockStyle.Fill, Multiline = true, ReadOnly = readOnly, ScrollBars = ScrollBars.Both, WordWrap = false,
            Font = Theme.Data,
        };
        Theme.NativeBox(t);
        return t;
    }

    /// <summary>TextBox sem borda dentro de um painel com respiro (.console do mockup).</summary>
    private static Control Padded(Control inner)
    {
        var p = new Panel { BackColor = Theme.Panel, Padding = new Padding(Theme.S(12), Theme.S(8), Theme.S(4), Theme.S(4)) };
        inner.Dock = DockStyle.Fill;
        p.Controls.Add(inner);
        return p;
    }

    private Control BuildMemoryTab()
    {
        var host = new Panel { BackColor = Theme.Panel };
        var bar = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Panel, Padding = new Padding(Theme.S(8), Theme.S(6), Theme.S(8), Theme.S(2)), WrapContents = false };
        var memRead = new NeonButton("◎", "Ler");
        var memWatch = new NeonButton("⌖", "Watchpoint (escrita)");
        var memWatchR = new NeonButton("◉", "Leitura");
        memRead.Click += async (_, _) => await Guard(ReadMemory);
        memWatch.Click += async (_, _) => await Guard(() => WatchSymbol("write"));
        memWatchR.Click += async (_, _) => await Guard(() => WatchSymbol("read"));
        _memAddr.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(ReadMemory); } };
        bar.Controls.AddRange([new Label { Text = "Variável do C, símbolo asm (ex.: bolas@Bola), endereço ou expressão:", AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall, Margin = new Padding(Theme.S(3), Theme.S(9), Theme.S(6), 0) },
            new Field(_memAddr, Theme.S(320)), memRead, memWatch, memWatchR]);
        var body = Padded(_memory);
        body.Dock = DockStyle.Fill;
        host.Controls.Add(body);
        host.Controls.Add(bar);
        return host;
    }

    private Control BuildConsoleTab()
    {
        var host = new Panel { BackColor = Theme.Panel };
        var row = new Panel { Dock = DockStyle.Bottom, Height = Theme.S(36), BackColor = Theme.Panel, Padding = new Padding(Theme.S(12), Theme.S(5), Theme.S(12), Theme.S(5)) };
        row.Paint += (_, e) => { using var pen = new Pen(Theme.Line); e.Graphics.DrawLine(pen, 0, 0, row.Width, 0); };
        var prompt = new Label { Text = "(gdb)", AutoSize = false, Dock = DockStyle.Left, Width = Theme.S(54), ForeColor = Theme.Acc, Font = Theme.Value, TextAlign = ContentAlignment.MiddleLeft };
        var field = new Field(_consoleInput, 0) { Dock = DockStyle.Fill };
        row.Controls.Add(field);
        row.Controls.Add(prompt);
        _consoleInput.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(ConsoleCommand); } };
        var body = Padded(_console);
        body.Dock = DockStyle.Fill;
        host.Controls.Add(body);
        host.Controls.Add(row);
        return host;
    }

    private readonly FlowLayoutPanel _sevBar = new()
    {
        Dock = DockStyle.Top, AutoSize = true, WrapContents = false, BackColor = Theme.Panel,
        Padding = new Padding(Theme.S(8), Theme.S(4), Theme.S(8), Theme.S(2)),
    };
    private readonly HashSet<string> _hiddenSeverities = [];
    private readonly Label _findingsInfo = new() { AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall };

    private Control BuildFindingsTab()
    {
        var host = new Panel { BackColor = Theme.Panel };
        var body = new SideBySide(_findingsList, _findingDetail, 380, "findings_detail") { Dock = DockStyle.Fill };
        host.Controls.Add(body);
        host.Controls.Add(_sevBar);
        UpdateSeverityBar();
        return host;
    }

    /// <summary>Um botao liga/desliga por severidade presente nos achados (erro, aviso e as que vierem).</summary>
    private void UpdateSeverityBar()
    {
        _sevBar.SuspendLayout();
        foreach (Control c in _sevBar.Controls.Cast<Control>().ToList()) { _sevBar.Controls.Remove(c); c.Dispose(); }
        _sevBar.Controls.Add(new Label { Text = "Mostrar:", AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall, Margin = new Padding(Theme.S(3), Theme.S(9), Theme.S(4), 0) });
        var counts = ActiveFindings.GroupBy(f => f["severity"]?.GetValue<string>() ?? "?")
            .OrderBy(g => NeonGrid.SeverityRank(g.Key)).ThenBy(g => g.Key, StringComparer.Ordinal);
        foreach (var g in counts)
        {
            string sev = g.Key;
            var b = new NeonButton("", $"{NeonGrid.SeverityLabel(sev)} ({g.Count()})") { Active = !_hiddenSeverities.Contains(sev) };
            b.Click += (_, _) =>
            {
                if (!_hiddenSeverities.Remove(sev)) _hiddenSeverities.Add(sev);
                b.Active = !_hiddenSeverities.Contains(sev);
                RebuildFindingRows();
            };
            _sevBar.Controls.Add(b);
        }
        int nSup = _findings.Count(IsSuppressed);
        if (nSup > 0)
        {
            var sb = new NeonButton("", $"suprimidos ({nSup})") { Active = _showSuppressed };
            sb.Click += (_, _) => { _showSuppressed = !_showSuppressed; sb.Active = _showSuppressed; RebuildFindingRows(); };
            _sevBar.Controls.Add(sb);
        }
        _findingsInfo.Margin = new Padding(Theme.S(12), Theme.S(9), 0, 0);
        _findingsInfo.Text = _findings.Count == 0 ? "" : "clique no cabeçalho para ordenar · botão direito no achado: suprimir, copiar…";
        _sevBar.Controls.Add(_findingsInfo);
        _sevBar.ResumeLayout();
    }

    /// <summary>Linhas da lista de achados conforme o filtro (a ordenacao fica com a tabela).</summary>
    private void RebuildFindingRows()
    {
        var keep = _findingsList.SelectedRow?.Tag;
        var rows = new List<GridRow>();
        int shown = 0, activeTotal = 0;
        foreach (var f in _findings)
        {
            string sev = f["severity"]?.GetValue<string>() ?? "?";
            bool sup = IsSuppressed(f);
            if (!sup) activeTotal++;
            if (_hiddenSeverities.Contains(sev) || sup && !_showSuppressed) continue;
            if (!sup) shown++;
            string where = $"{f["location"]!["file"]!.GetValue<string>()}:{f["location"]!["line"]!.GetValue<int>()}";
            rows.Add(sup
                ? new GridRow("suprim.", f["id"]!.GetValue<string>(), where, (f["function"] ?? f["source"])?.GetValue<string>() ?? "",
                      $"[suprimido por {f["suppressed"]}] {f["message"]}".Replace('\n', ' ')) { Tag = f, Fore = Theme.Dim }
                : new GridRow(NeonGrid.SeverityLabel(sev), f["id"]!.GetValue<string>(), where,
                      (f["function"] ?? f["source"])?.GetValue<string>() ?? "", f["message"]!.GetValue<string>().Replace('\n', ' '))
                  { Tag = f, Severity = sev, CellFore = [null, Theme.Ink, Theme.Ink, Theme.Mut, Theme.Ink] });
        }
        // os servers mandam a lista inteira a cada mudanca: a selecao segue o mesmo achado, e a rolagem fica
        _findingsList.UpdateRows(rows, shownRows => keep == null ? 0 : IndexOfFinding(shownRows, (JsonObject)keep));
        // sem licenca nada foi analisado: lista vazia nao quer dizer codigo sem problemas (no Modo Editor os achados sao dos servers)
        if (LicenseBlocks && !EditorMode) _findingDetail.SetBlocks([new DocBlock("Sem análise: a licença não permite agora. Veja Licença no menu.", Theme.Ui, Theme.Warn)]);
        else if (rows.Count == 0) _findingDetail.SetBlocks([new DocBlock(activeTotal == 0 ? "Nenhum achado." : "Nenhum achado com esse filtro.", Theme.Ui, activeTotal == 0 ? Theme.Ok : Theme.Mut)]);
        _tabFindings.Badge = shown == activeTotal ? activeTotal.ToString(CultureInfo.InvariantCulture) : $"{shown}/{activeTotal}";
        _bottomTabs.Refresh(_tabFindings);
    }

    /// <summary>Linha do achado, ou a do mesmo achado mais perto (o texto pode ter andado); 0 se sumiu.</summary>
    private static int IndexOfFinding(IReadOnlyList<GridRow> rows, JsonObject wanted)
    {
        string Key(JsonObject f) => $"{f["id"]}|{f["path"]}|{f["message"]}";
        int Line(JsonObject f) => f["location"]!["line"]!.GetValue<int>();
        string key = Key(wanted);
        int line = Line(wanted), best = -1, distance = int.MaxValue;
        for (int i = 0; i < rows.Count; i++)
        {
            if (rows[i].Tag is not JsonObject f) continue;
            if (ReferenceEquals(f, wanted)) return i;
            if (Math.Abs(Line(f) - line) is var far && far < distance && Key(f) == key) (best, distance) = (i, far);
        }
        return Math.Max(best, 0);
    }

    private Control BuildSearchTab()
    {
        var host = new Panel { BackColor = Theme.Panel };
        var bar = new FlowLayoutPanel { Dock = DockStyle.Top, AutoSize = true, BackColor = Theme.Panel, Padding = new Padding(Theme.S(8), Theme.S(6), Theme.S(8), Theme.S(2)), WrapContents = false };
        var go = new NeonButton("◎", "Buscar");
        go.Click += async (_, _) => await Guard(SearchProject);
        _searchCase.Click += (_, _) => _searchCase.Active = !_searchCase.Active;
        _searchBox.KeyDown += async (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; await Guard(SearchProject); } };
        _searchInfo.Margin = new Padding(Theme.S(10), Theme.S(9), 0, 0);
        bar.Controls.AddRange([new Label { Text = "Texto em todos os arquivos do projeto:", AutoSize = true, ForeColor = Theme.Mut, Font = Theme.UiSmall, Margin = new Padding(Theme.S(3), Theme.S(9), Theme.S(6), 0) },
            new Field(_searchBox, Theme.S(340)), _searchCase, go, _searchInfo]);
        _searchResults.AddColumn("Arquivo:linha", 240);
        _searchResults.AddColumn("Texto", 400, flex: true);
        _searchResults.Painter = PaintSearchCell;
        _searchResults.Dock = DockStyle.Fill;
        _searchResults.ItemActivate += async (_, _) =>
        {
            if (_searchResults.SelectedRow?.Tag is not SearchHit h) return;
            await Guard(async () =>
            {
                var view = await OpenFile(h.Path, 0);
                if (view == null) return;
                view.Select(h.Line, h.Col, h.Length);
                view.Focus();
            });
        };
        host.Controls.Add(_searchResults);
        host.Controls.Add(bar);
        return host;
    }

    /// <summary>Coluna "Texto" da busca: a ocorrencia fica destacada como no editor.</summary>
    private static bool PaintSearchCell(Graphics g, Rectangle r, GridRow row, int col, Color fore)
    {
        if (col != 1 || row.Tag is not SearchHit h) return false;
        float cw = Theme.Measure("MMMMMMMMMM", Theme.Data).Width / 10f;
        var hr = new RectangleF(r.X + h.VisualCol * cw, r.Y + Theme.S(3), Math.Max(2, h.VisualLength * cw), r.Height - Theme.S(6));
        if (hr.X < r.Right)
        {
            using var b = new SolidBrush(Theme.Alpha(Theme.Num, 0.22));
            using var pen = new Pen(Theme.Alpha(Theme.Num, 0.6));
            g.FillRectangle(b, hr);
            g.DrawRectangle(pen, hr.X, hr.Y, hr.Width, hr.Height);
        }
        Theme.Text(g, row.Cells[1], Theme.Data, Theme.Ink, r);
        return true;
    }

    private void OpenProjectSearch()
    {
        SetFocusMode(false); // a busca fica nas abas de baixo
        _bottomTabs.Select(_tabSearch);
        string sel = CurrentView?.SelectedText ?? "";
        if (sel.Length > 0 && !sel.Contains('\n')) _searchBox.Text = sel;
        _searchBox.Focus();
        _searchBox.SelectAll();
    }

    private async Task SearchProject()
    {
        string q = _searchBox.Text;
        if (q.Length == 0) return;
        bool matchCase = _searchCase.Active;
        string? folder = OpenFolder, walk = _editorFolder;
        // arquivos abertos entram com o texto do editor (inclusive o que ainda nao foi salvo)
        var open = _editors.ToDictionary(kv => kv.Key, kv => kv.Value.View.SourceText, StringComparer.OrdinalIgnoreCase);
        var known = _projectFiles.Select(Path.GetFullPath).ToList();
        _searchInfo.Text = "buscando…";
        const int limit = 5000;
        var (hits, fileCount, total) = await Task.Run(() =>
        {
            var files = (walk != null ? FolderFiles.Enumerate(walk) : known).Concat(open.Keys).Distinct(StringComparer.OrdinalIgnoreCase);
            var list = new List<(SearchHit Hit, string Text)>();
            int withHits = 0, read = 0;
            var cmp = matchCase ? StringComparison.Ordinal : StringComparison.OrdinalIgnoreCase;
            foreach (var path in files)
            {
                if (list.Count >= limit) break;
                string text;
                if (!open.TryGetValue(path, out var t))
                {
                    if (walk != null && !PathOps.LooksLikeText(path)) continue; // imagem, executavel...
                    try { text = TextFile.Read(path).Text; }
                    catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { continue; }
                }
                else text = t;
                read++;
                bool any = false;
                var lines = text.Replace("\r\n", "\n").Split('\n');
                for (int n = 0; n < lines.Length && list.Count < limit; n++)
                {
                    string line = lines[n];
                    for (int i = line.IndexOf(q, cmp); i >= 0 && list.Count < limit; i = line.IndexOf(q, i + q.Length, cmp))
                    {
                        var (shown, v0, vlen) = SearchExcerpt(line, i, q.Length);
                        list.Add((new SearchHit(path, n + 1, i, q.Length, v0, vlen), shown));
                        any = true;
                    }
                }
                if (any) withHits++;
            }
            return (list, withHits, read);
        });
        if (folder != OpenFolder) return; // outra pasta aberta enquanto buscava
        var rows = new List<GridRow>();
        foreach (var (h, text) in hits)
        {
            string rel = folder != null && h.Path.StartsWith(folder, StringComparison.OrdinalIgnoreCase) ? Path.GetRelativePath(folder, h.Path).Replace('\\', '/') : Path.GetFileName(h.Path);
            rows.Add(new GridRow($"{rel}:{h.Line}", text) { Tag = h, CellFore = [Theme.Mut, null] });
        }
        _searchResults.SetRows(rows);
        if (rows.Count > 0) _searchResults.SelectedIndex = 0;
        _tabSearch.Badge = rows.Count > 0 ? (rows.Count >= limit ? $"{limit}+" : rows.Count.ToString(CultureInfo.InvariantCulture)) : null;
        _bottomTabs.Refresh(_tabSearch);
        _searchInfo.Text = rows.Count == 0 ? $"nada encontrado em {total} arquivos"
            : $"{rows.Count}{(rows.Count >= limit ? "+ (limite)" : "")} ocorrência{(rows.Count == 1 ? "" : "s")} em {fileCount} arquivo{(fileCount == 1 ? "" : "s")}";
    }

    /// <summary>Texto da linha para a lista, sem a indentacao, e onde a ocorrencia cai nele. Linha enorme (arquivo
    /// minificado) vira so o trecho em volta.</summary>
    internal static (string Text, int VisualCol, int VisualLength) SearchExcerpt(string line, int col, int length)
    {
        const int before = 60, max = 400;
        string prefix = "";
        if (line.Length > max)
        {
            int from = Math.Max(0, col - before);
            line = line.Substring(from, Math.Min(max, line.Length - from));
            col -= from;
            length = Math.Min(length, line.Length - col);
            if (from > 0) prefix = "…";
        }
        int lead = CodeView.VisualCol(line, line.Length - line.TrimStart().Length);
        int v0 = CodeView.VisualCol(line, col) - lead;
        return (prefix + CodeView.ExpandTabs(line).TrimStart(), v0 + prefix.Length, CodeView.VisualCol(line, col + length) - lead - v0);
    }

    private void GoToLineDialog()
    {
        if (CurrentView is not CodeView view) return;
        string? text = Prompt("Ir para a linha", $"Linha (1 a {view.LineCount}):");
        if (text == null || !int.TryParse(text.Trim(), out int n)) return;
        view.GoToLine(Math.Clamp(n, 1, view.LineCount));
        view.Focus();
    }

    private CodeView? CurrentView => _editorTabs.Selected?.Content as CodeView;

    private async Task Guard(Func<Task> act)
    {
        try { await act(); }
        catch (BackendException ex) { Log("erro: " + ex.Message); Announce("erro: " + ex.Message); }
        catch (Exception ex) { Log("erro: " + ex.Message); MessageBox.Show(this, ex.Message, "asmdbg", MessageBoxButtons.OK, MessageBoxIcon.Warning); }
    }

    private void Log(string text)
    {
        _output.AppendText(text.Replace("\n", Environment.NewLine) + (text.EndsWith('\n') ? "" : Environment.NewLine));
    }

    private void SetState(string s) => _statusView.Set(state: s);

    /// <summary>Resposta que o usuario precisa ver: no modo foco a barra de status some, entao vai tambem como aviso.</summary>
    private void Announce(string s)
    {
        SetState(s);
        if (_shell.FocusMode && !EditorMode) _toast.Show(Clip(s.Split('\n')[0]), 2600);
    }

    private const string FocusTip = "Modo foco: só o código e esta barra (Shift+Alt+Enter)";
    private const string LeaveFocusTip = "Sair do modo foco: devolve os painéis (Shift+Alt+Enter)";

    private void SetFocusMode(bool on)
    {
        if (_shell.FocusMode == on) return;
        // esconder o painel que tem o teclado jogaria o foco num controle qualquer
        bool editorHadFocus = _paneCode.ContainsFocus;
        _shell.FocusMode = on;
        _btnFocus.Active = on;
        _btnFocus.Tip = on ? LeaveFocusTip : FocusTip;
        _top.Refresh();
        if (on && !editorHadFocus) _editorTabs.Selected?.Content.Focus();
    }

    private void SetRun(RunState s)
    {
        _run = s;
        _top.State = s;
    }

    private void UpdateButtons()
    {
        bool has = _backend != null && !_busy;
        bool runnable = _program != null || IsCMakeProject || IsComProject;
        _btnRun.Enabled = has && (_stopped || runnable);
        _btnRun.Label = _stopped ? "Continuar" : "Executar";
        _btnRestart.Enabled = has && runnable;
        _btnRebuild.Enabled = has && _root != null;
        _btnPause.Enabled = _busy;
        _btnStop.Enabled = _stopped || _busy;
        foreach (var b in new[] { _btnStep, _btnNext, _btnStepI, _btnNextI, _btnFinish }) b.Enabled = has && (_stopped || _program != null);
        _btnBack.Enabled = _btnBackCont.Enabled = has && _stopped && IsComProject;
        _btnBack.Visible = _btnBackCont.Visible = _btnDos.Visible = IsComProject;
        _btnRecord.Enabled = _backend != null && (!_busy || _flowRecording);
        _btnRecord.Icon = _flowRecording ? BarIcon.Stop : BarIcon.Record;
        _btnRecord.Label = _flowRecording ? "Parar gravação" : "Gravar";
        _top.Refresh(relayout: true);
    }

    private static string Hex(long v) => "0x" + v.ToString("x16");
    private static string Hex12(long v) => "0x" + v.ToString("x12");

    private static long ToLong(JsonNode? n)
    {
        if (n == null) return 0;
        try { return n.GetValue<long>(); }
        catch (Exception) { return (long)n.GetValue<double>(); }
    }

    private void UpdateCodeHeader()
    {
        var view = CurrentView;
        if (view == null) UpdateEditorStatus();
        if (view == null && _docsPage != null && _editorTabs.Selected == _docsPage) { _paneCode.Title = "Documentação"; _paneCode.Note = ""; return; }
        if (view == null && _toolsPage != null && _editorTabs.Selected == _toolsPage) { _paneCode.Title = "Ferramentas"; _paneCode.Note = ""; return; }
        if (view == null && _startPage != null && _editorTabs.Selected == _startPage) { _paneCode.Title = "Início"; _paneCode.Note = ""; return; }
        UpdateEditorStatus();
        if (view == null) { _paneCode.Title = "Código"; _paneCode.Note = ""; _files.ActivePath = null; _project.ActivePath = null; return; }
        string path = view.FilePath;
        _paneCode.Title = OpenFolder is { } folder && path.StartsWith(folder, StringComparison.OrdinalIgnoreCase) ? Path.GetRelativePath(folder, path).Replace('\\', '/') : Path.GetFileName(path);
        int line = string.Equals(path, _curFile, StringComparison.OrdinalIgnoreCase) && _curLine > 0 ? _curLine : view.MarkedLine > 0 ? view.MarkedLine : view.CaretLine;
        _paneCode.Note = FunctionAt(path, line) ?? "";
        _files.ActivePath = path;
        _project.ActivePath = path;
    }

    private string? FunctionAt(string path, int line)
    {
        string? best = null;
        int bestLine = 0;
        foreach (var (name, p, l) in _functionList)
            if (l <= line && l > bestLine && string.Equals(Path.GetFullPath(p), path, StringComparison.OrdinalIgnoreCase)) { best = name; bestLine = l; }
        return best;
    }

    private void ShowBoot(string[] args)
    {
        if (!Theme.Decoration || !Theme.Motion) return;
        string target = args.FirstOrDefault(a => !a.StartsWith("--", StringComparison.Ordinal)) is string t ? Path.GetFileName(t.TrimEnd('\\', '/')) : "nenhum";
        _boot = new BootOverlay([
            "",
            "        ▄▀█ █▀ █▀▄▀█ █▀▄ █▄▄ █▀▀",
            "        █▀█ ▄█ █░▀░█ █▄▀ █▄█ █▄█",
            "",
            "   ── NASM + C · x86-64 · gdb/mi ──",
            "",
            $"   versão .................... {BootOverlay.Version}",
            $"   projeto ................... {target}",
            $"   núcleo .................... {_backendStatus}",
            "",
            "   >>> PRONTO PARA CORRER",
        ]);
        _boot.Finished += () => _boot = null;
        Controls.Add(_boot);
        _boot.BringToFront();
        _boot.Start();
    }

    // ───────────────────────── backend ─────────────────────────
    private void StartBackend(string[] args)
    {
        try
        {
            _backend = new Backend();
            _backend.EventReceived += ev => BeginInvoke(() => OnEvent(ev));
            _backend.Log += line => BeginInvoke(() => Log("[asmdbg] " + line));
            Log($"servidor: {_backend.CorePath}");
            _backendStatus = "ok";
            UpdateButtons();
            _ = StartUpdates();
        }
        catch (Exception ex)
        {
            _backendStatus = "erro";
            MessageBox.Show(this, "Não consegui iniciar o servidor do asmdbg: " + ex.Message, "asmdbg");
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
                _libs.AddRow(new GridRow(p, sys ? "sistema" : "fora do sistema (confira)") { CellFore = [null, sys ? Theme.Mut : Theme.Warn] });
                break;
            }
            case "running":
                SetState("executando…");
                SetRun(RunState.Running);
                break;
            case "license":
                _ = Guard(() => OnLicenseChanged(ev));
                break;
            case "log":
                Log(ev["text"]?.GetValue<string>() ?? "");
                break;
            case "dos_speaker":
                _dosScreen?.SetSpeaker(ev["freq"]?.GetValue<int>() ?? 0);
                break;
            case "program_exited" when ev["dos"]?.GetValue<bool>() == true:
                OnDosProgramExited(ev);
                break;
            case "program_exited":
            {
                int code = ev["code"]?.GetValue<int>() ?? 0;
                string msg = $"[programa] terminou com código {code}" + (code < 0 || code > 255 ? $" ({ev["hex"]?.GetValue<string>()})" : "");
                Log(msg);
                SetState(msg[11..]);
                break;
            }
        }
    }

    // ───────────────────────── projeto ─────────────────────────
    private async Task OpenProjectDialog()
    {
        using var dlg = new FolderBrowserDialog { Description = "Pasta do projeto", UseDescriptionForTitle = true };
        if (dlg.ShowDialog(this) == DialogResult.OK) await OpenTarget(dlg.SelectedPath);
    }

    /// <summary>Assistente do novo projeto: o servidor cria os arquivos, depois abre a pasta e o main.</summary>
    private async Task NewProject()
    {
        if (!await RequireLicense()) return;
        JsonObject? created = null;
        using var dlg = new NewProjectDialog(async o =>
        {
            try
            {
                created = await _backend!.Call("new_project", new
                {
                    name = o.Name, location = o.Location, platforms = o.Platforms, main_lang = o.MainLang,
                    wrapper = o.Wrapper, sample = o.Sample, git = o.Git, toml = o.Toml, kind = o.Kind, platform_inc = o.PlatformInc,
                }) as JsonObject;
                return null;
            }
            catch (BackendException ex) { return ex.Message; }
        }, OpenFolder != null ? Path.GetDirectoryName(OpenFolder) ?? Theme.NewProjectDir : Theme.NewProjectDir);
        if (dlg.ShowDialog(this) != DialogResult.OK || dlg.Result == null || created == null) return;
        Theme.NewProjectDir = dlg.Result.Location;
        string root = created["root"]!.GetValue<string>();
        Log($"[novo projeto] {root}");
        foreach (var n in created["notes"]?.AsArray() ?? []) Log("[novo projeto] " + n?.GetValue<string>());
        await Open(new { folder = root });
        string? main = created["main"]?.GetValue<string>();
        if (main != null && File.Exists(main)) await OpenFile(main, 0);
        SetState("projeto criado: Executar (F5) configura, compila e roda");
    }

    // ───────────────────────── navegacao (E4) ─────────────────────────
    private readonly NavHistory _nav = new();

    private async Task NavigateHistory(int dir)
    {
        var pos = dir < 0 ? _nav.Back() : _nav.Forward();
        if (pos == null) return;
        var view = await OpenFile(pos.Value.Path, 0);
        view?.Select(pos.Value.Line, pos.Value.Col, 0);
        view?.Focus();
    }

    /// <summary>F12: definicao do simbolo sob o cursor (label, local, struc/campo, macro, funcao C).</summary>
    private async Task GoToDefinition()
    {
        if (EditorMode) { await NavigateWithServer(references: false); return; }
        if (_backend == null || CurrentView is not CodeView view) return;
        string? word = view.WordAtCaret();
        if (string.IsNullOrEmpty(word)) { Announce("F12: coloque o cursor num nome"); return; }
        var res = await _backend.Call("definition", new { file = view.FilePath, line = view.CaretLine, col = view.CaretColumn, word }) as JsonObject;
        var defs = res?["defs"]?.AsArray().Select(d => d!.AsObject()).ToList() ?? [];
        string name = res?["word"]?.GetValue<string>() ?? word;
        if (defs.Count == 0)
        {
            var ext = res?["externs"]?.AsArray().FirstOrDefault()?.AsObject();
            Announce(ext != null ? $"{name} é externo (declarado com extern; definido fora do projeto) — F1 abre a documentação"
                                 : $"definição de {name} não encontrada no projeto");
            return;
        }
        if (defs.Count > 1) ShowNavResults($"definições de {name}", defs.Select(d => (d["file"]!.GetValue<string>(), d["line"]!.GetValue<int>(), d["col"]?.GetValue<int>() ?? 0, name.Length)).ToList());
        var first = defs[0];
        _nav.Jump((view.FilePath, view.CaretLine, 0), (first["file"]!.GetValue<string>(), first["line"]!.GetValue<int>(), first["col"]?.GetValue<int>() ?? 0));
        var target = await OpenFile(first["file"]!.GetValue<string>(), 0);
        if (target == null) return;
        string shown = first["kind"]?.GetValue<string>() is "local" or "field" ? "." + name.Split('.').Last() : name;
        target.Select(first["line"]!.GetValue<int>(), first["col"]?.GetValue<int>() ?? 0, shown.Length);
        target.Focus();
        SetState($"{name}: {first["kind"]} em {Path.GetFileName(first["file"]!.GetValue<string>())}:{first["line"]}" + (defs.Count > 1 ? $" (+{defs.Count - 1} na aba Busca)" : ""));
    }

    /// <summary>Shift+F12: usos do simbolo sob o cursor na aba Busca.</summary>
    private async Task FindReferences()
    {
        if (EditorMode) { await NavigateWithServer(references: true); return; }
        if (_backend == null || CurrentView is not CodeView view) return;
        string? word = view.WordAtCaret();
        if (string.IsNullOrEmpty(word)) { Announce("Shift+F12: coloque o cursor num nome"); return; }
        var res = await _backend.Call("references", new { file = view.FilePath, line = view.CaretLine, col = view.CaretColumn, word }) as JsonObject;
        var hits = res?["hits"]?.AsArray().Select(h => h!.AsObject()).ToList() ?? [];
        string name = res?["word"]?.GetValue<string>() ?? word;
        ShowNavResults($"usos de {name}", hits.Select(h => (h["file"]!.GetValue<string>(), h["line"]!.GetValue<int>(), h["col"]!.GetValue<int>(), h["length"]!.GetValue<int>())).ToList(),
            hits.Select(h => h["definition"]?.GetValue<bool>() == true).ToList());
        SetState($"{hits.Count} uso{(hits.Count == 1 ? "" : "s")} de {name}");
    }

    /// <summary>Lista de posicoes na aba Busca (mesmas linhas e destaque da busca no projeto).</summary>
    private void ShowNavResults(string title, List<(string Path, int Line, int Col, int Length)> items, List<bool>? isDef = null)
    {
        var rows = new List<GridRow>();
        var cache = new Dictionary<string, string[]>(StringComparer.OrdinalIgnoreCase);
        for (int k = 0; k < items.Count; k++)
        {
            var (path, line, col, len) = items[k];
            if (!cache.TryGetValue(path, out var lines))
            {
                string text = _editors.TryGetValue(Path.GetFullPath(path), out var ed) ? ed.View.SourceText : File.Exists(path) ? File.ReadAllText(path) : "";
                cache[path] = lines = text.Replace("\r\n", "\n").Split('\n');
            }
            string raw = line - 1 < lines.Length ? lines[line - 1] : "";
            int lead = CodeView.VisualCol(raw, raw.Length - raw.TrimStart().Length);
            int v0 = CodeView.VisualCol(raw, Math.Min(col, raw.Length)) - lead;
            var hit = new SearchHit(path, line, col, len, v0, CodeView.VisualCol(raw, Math.Min(col + len, raw.Length)) - lead - v0);
            string rel = OpenFolder is { } folder && PathOps.IsUnder(path, folder) ? Path.GetRelativePath(folder, path).Replace('\\', '/') : Path.GetFileName(path);
            bool def = isDef != null && isDef[k];
            rows.Add(new GridRow($"{rel}:{line}" + (def ? "  (definição)" : ""), CodeView.ExpandTabs(raw).TrimStart()) { Tag = hit, CellFore = [def ? Theme.Acc2 : Theme.Mut, null] });
        }
        _searchResults.SetRows(rows);
        _tabSearch.Badge = rows.Count > 0 ? rows.Count.ToString(CultureInfo.InvariantCulture) : null;
        _bottomTabs.Refresh(_tabSearch);
        _searchInfo.Text = title + $": {rows.Count}";
        SetFocusMode(false); // a lista fica nas abas de baixo
        _bottomTabs.Select(_tabSearch);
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
        if (!ConfirmUnsaved(_editors.ToList(), "Abrir projeto")) return;
        SetState("abrindo…");
        var res = await _backend.Call("open", args) as JsonObject;
        if (res == null) return;
        ClearEditors();
        _editorFolder = null;
        StopLanguageServers();
        ApplyCheckResult(null);
        _buildDiags = [];
        ApplyMode();
        _root = res["root"]?.GetValue<string>();
        _target = res["target"]?.GetValue<string>();
        _comOutput = res["output"]?.GetValue<string>();
        _program = IsComProject ? res["program"]?.GetValue<string>() : res["program"]?.GetValue<string>() ?? _program;
        if (_root != null) { Theme.AddRecentProject(_root); _start.Reload(); }
        WatchProject(_root);
        _terminals.ProjectChanged();
        if (_startPage != null) { _editorTabs.Remove(_startPage); _startPage = null; }
        foreach (var n in res["notes"]?.AsArray() ?? []) Log(n?.GetValue<string>() ?? "");
        Text = $"asmdbg — {(_root ?? _program ?? "")}";
        _project.SetRoot(_root ?? (_program != null ? Path.GetDirectoryName(_program) : null));
        ApplyProjectInfo(res);
        SetState(IsComProject ? (_target == "exe" ? "projeto DOS .EXE: Executar compila (nasm -f obj + linker) e roda no emulador de DOS"
            : "projeto DOS .COM: Executar compila (nasm -f bin) e roda no emulador de DOS") : _program != null ? "pronto" : "projeto aberto (escolha o executável)");
        _stopped = false;
        SetRun(RunState.None);
        _statusView.Set(right: (IsComProject ? "emulador 8086 · " : "gdb/mi · ") + (_root != null ? Path.GetFileName(_root) : Path.GetFileName(_program ?? "")));
        UpdateButtons();
        if (_root != null)
        {
            try { var ts0 = await _backend.Call("tools_status", new { root = _root }) as JsonObject; SetBuildTypeLabel(ts0?["project"]?["build_type"]?.GetValue<string>()); }
            catch (BackendException) { }
        }
        if (_root != null)
        {
            // sem ferramentas a analise falha, mas o projeto continua aberto (o build oferece o download)
            try { await RunCheck(); }
            catch (BackendException ex) { SetState("análise indisponível: " + ex.Message); Log("[análise] " + ex.Message); }
        }
        var first = res["files"]?.AsArray().FirstOrDefault()?.GetValue<string>();
        if (first != null && !EditorMode) await OpenFile(first, 0); // o Modo Editor pode ter sido aberto durante a analise
    }

    /// <summary>Lista de codigo (aba Arquivos) e funcoes a partir da resposta de open/reload.</summary>
    private void ApplyProjectInfo(JsonObject res)
    {
        var files = new List<(string, string)>();
        _projectFiles.Clear();
        foreach (var f in res["files"]?.AsArray() ?? [])
        {
            string path = f!.GetValue<string>();
            _projectFiles.Add(path);
            string dir = Path.GetDirectoryName(path) ?? "";
            string label = _root != null && dir.StartsWith(_root, StringComparison.OrdinalIgnoreCase) ? Path.GetRelativePath(_root, dir) : dir;
            files.Add((label == "." ? Path.GetFileName(_root ?? dir) : label.Replace('\\', '/'), path));
        }
        _files.SetFiles(files);
        _functionList.Clear();
        var rows = new List<GridRow>();
        foreach (var fn in res["functions"]?.AsArray() ?? [])
        {
            string p = fn!["file"]!.GetValue<string>();
            int l = fn["line"]!.GetValue<int>();
            string name = fn["name"]!.GetValue<string>();
            _functionList.Add((name, p, l));
            rows.Add(new GridRow(name, $"{Path.GetFileName(p)}:{l}") { Tag = (p, l), CellFore = [null, Theme.Dim] });
        }
        _functions.SetRows(rows);
    }

    private async Task RunCheck()
    {
        if (_backend == null) return;
        if (LicenseBlocks) { ApplyCheckResult(null); SetState("análise bloqueada: veja Licença no menu"); return; }
        SetState("analisando…");
        _bottomTabs.Select(_tabFindings);
        _bottomTabs.Scanning = true;
        JsonObject? res;
        try { res = await _backend.Call("check") as JsonObject; }
        finally { _bottomTabs.Scanning = false; }
        if (EditorMode) return; // aberto no meio da analise
        var (errors, warns, suppressed) = ApplyCheckResult(res);
        SetState("análise concluída");
        _toast.Show($"ANÁLISE COMPLETA · {errors} ERRO{(errors == 1 ? "" : "S")} · {warns} AVISO{(warns == 1 ? "" : "S")}"
                    + (suppressed > 0 ? $" · {suppressed} SUPRIMIDO{(suppressed == 1 ? "" : "S")}" : ""), 2400);
    }

    /// <summary>Achados de check/suppress (inclui os suprimidos, marcados) para lista, arvore e editores.</summary>
    private (int Errors, int Warnings, int Suppressed) ApplyCheckResult(JsonObject? res)
    {
        _findings = res?["findings"]?.AsArray().Select(n => n!.AsObject()).ToList() ?? [];
        _suppressFile = res?["suppress_file"]?.GetValue<string>();
        var active = ActiveFindings.ToList();
        // severidade que sumiu dos achados nao fica escondida para a proxima vez
        // (no Modo Editor a lista muda a cada tecla: o filtro fica ate trocar de pasta)
        if (res == null) _hiddenSeverities.Clear();
        else if (!EditorMode) _hiddenSeverities.IntersectWith(_findings.Select(f => f["severity"]?.GetValue<string>() ?? "?"));
        UpdateSeverityBar();
        RebuildFindingRows();
        int errors = active.Count(f => f["severity"]!.GetValue<string>() == "error");
        int suppressed = _findings.Count - active.Count;
        _tabFindings.BadgeColor = !EditorMode ? Theme.Acc : errors > 0 ? Theme.Err : Theme.Warn;
        _tabFindings.Tip = $"{(EditorMode ? "Erros, avisos e lints dos language servers" : "Achados do analisador")}: {active.Count} ({errors} erro{(errors == 1 ? "" : "s")})"
                           + (suppressed > 0 ? $"; {suppressed} suprimido{(suppressed == 1 ? "" : "s")}" : "");
        _bottomTabs.Refresh(_tabFindings);
        _files.SetBadges(active.Select(f => (Path.GetFullPath(f["path"]!.GetValue<string>()), f["severity"]!.GetValue<string>())));
        foreach (var (path, ed) in _editors) ApplyFindings(path, ed.View);
        return (errors, active.Count - errors, suppressed);
    }

    private void ApplyFindings(string path, CodeView view)
    {
        ApplyBuildErrors(path, view);
        view.Findings.Clear();
        if (EditorMode) { view.Invalidate(); return; } // ja marcados no trecho exato (view.Diagnostics)
        foreach (var f in ActiveFindings)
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
        if (_findingsList.SelectedRow?.Tag is not JsonObject f) return;
        var blocks = new List<DocBlock>
        {
            new(f["title"]?.ToString() is { Length: > 0 } title ? $"{f["id"]} · {title}" : $"{f["id"]}", Theme.UiBold, Theme.Ink),
            new($"{f["location"]!["file"]}:{f["location"]!["line"]}" + (f["function"] != null ? $" · {f["function"]}" : "") + $" · {NeonGrid.SeverityLabel(f["severity"]?.GetValue<string>() ?? "?")}", Theme.UiSmall, Theme.Mut),
            new(f["message"]!.GetValue<string>(), Theme.Ui, Theme.Ink, SpaceBefore: 6),
        };
        var chain = f["chain"]?.AsArray();
        if (chain != null && chain.Count > 0)
        {
            blocks.Add(new DocBlock("cadeia", Theme.TitleSmall, Theme.Acc2, SpaceBefore: 6));
            int k = 1;
            foreach (var c in chain) blocks.Add(new DocBlock($"{k++}. {c!.GetValue<string>()}", Theme.UiSmall, Theme.Mut, Indent: 6));
        }
        if (f["origin"] is JsonObject o) blocks.Add(new DocBlock($"origem: {o["file"]}:{o["line"]} (call onde o desalinhamento entrou)", Theme.UiSmall, Theme.Mut, SpaceBefore: 4));
        foreach (var r in f["related"]?.AsArray() ?? []) blocks.Add(new DocBlock($"relacionado: {r!["file"]}:{r["line"]}", Theme.UiSmall, Theme.Mut));
        string? hint = f["hint"]?.GetValue<string>();
        if (!string.IsNullOrEmpty(hint)) blocks.Add(new DocBlock(hint, Theme.UiSmall, Theme.Mut, SpaceBefore: 8, Boxed: true, BoxTitle: "Como corrigir"));
        if (IsSuppressed(f))
            blocks.Insert(0, new DocBlock(f["suppressed_local"]?.GetValue<bool>() == true
                ? $"Suprimido por \"{f["suppressed"]}\" em {SuppressName} (botão direito → Remover supressão)."
                : $"Suprimido por \"{f["suppressed"]}\" no [suppress] do asmdbg.toml (remova editando esse arquivo).",
                Theme.UiSmall, Theme.Warn, SpaceBefore: 0));
        _findingDetail.SetBlocks(blocks);
    }

    private async Task JumpToFinding() { if (_findingsList.SelectedRow?.Tag is JsonObject f) await OpenFinding(f); }

    private async Task OpenFinding(JsonObject f)
    {
        if (_lints.TryGetValue(f, out var lint))
        {
            string file = f["path"]!.GetValue<string>();
            if (!File.Exists(file)) { Announce("arquivo não encontrado: " + file); return; }
            if (await OpenFile(file, 0) is not { } target) return;
            target.Select(lint.Line + 1, lint.Col, 0);
            target.Focus();
            return;
        }
        await OpenFile(f["path"]!.GetValue<string>(), f["location"]!["line"]!.GetValue<int>(), mark: true);
    }

    // ───────────────────────── editores ─────────────────────────
    private async Task<CodeView?> OpenFile(string path, int line, bool mark = false)
    {
        if (_backend == null && !EditorMode) return null;
        path = Path.GetFullPath(path);
        while (_opening.TryGetValue(path, out var pending)) await pending;
        if (!_editors.TryGetValue(path, out var ed))
        {
            // assincrono: quem espera so retoma depois deste OpenFile registrar o editor (sem await ate la)
            var loading = new TaskCompletionSource(TaskCreationOptions.RunContinuationsAsynchronously);
            _opening[path] = loading.Task;
            (string Text, System.Text.Encoding Encoding, int[] CodeLines)? source;
            try { source = await ReadSource(path); }
            finally { _opening.Remove(path); loading.SetResult(); }
            if (source is not { } src) return null;
            var view = new CodeView { Dock = DockStyle.Fill, EditorOnly = EditorMode, FileEncoding = src.Encoding };
            view.SetText(path, src.Text, src.CodeLines);
            view.BreakpointToggled += async l => await Guard(() => ToggleBreakpoint(view, l));
            if (!EditorMode) view.WordActivated += async w => { _memAddr.Text = w; _bottomTabs.Select(_tabMemory); await Guard(ReadMemory); };
            foreach (var ((p, l), _) in _bpIds) if (string.Equals(p, path, StringComparison.OrdinalIgnoreCase)) view.Breakpoints.Add(l);
            if (_lastGp != null) view.SetRegisterValues(_lastGp, _lastXmm);
            var page = _editorTabs.Add(Path.GetFileName(path), view);
            page.Tip = path;
            view.ContentChanged += () => { page.Text = Path.GetFileName(view.FilePath) + " *"; _editorTabs.Refresh(page); ScheduleLiveCheck(); };
            view.CaretMoved += UpdateCodeHeader;
            if (!EditorMode && (view.IsAsm || view.Language == Language.C)) _ = new CompletionController(view, () => _backend == null || _root == null ? null : (cmd, a) => _backend.Call(cmd, a));
            ed = (page, view);
            _editors[path] = ed;
            RememberFileState(path);
            ApplyFindings(path, view);
            ApplyFrameMarkers();
            if (_servers != null) { _servers.Attach(view); UpdateServerStatus(); }
        }
        else if (FileChangedExternally(path))
        {
            await ReloadFromDisk(path, ed.View);
        }
        _editorTabs.Select(ed.Page);
        if (line > 0)
        {
            if (mark) ed.View.MarkLine(line);
            else ed.View.ScrollTo(line);
        }
        UpdateCodeHeader();
        return ed.View;
    }

    /// <summary>Fecha abas do editor; com alteracoes nao salvas pergunta uma vez (salvar / descartar / cancelar).</summary>
    private async Task CloseEditors(IReadOnlyList<TabItem> pages)
    {
        if (_docsPage != null && pages.Contains(_docsPage))
        {
            _editorTabs.Remove(_docsPage);   // o painel continua vivo: reabrir mantem historico e busca
            _docsPage = null;
            UpdateCodeHeader();
        }
        if (_startPage != null && pages.Contains(_startPage))
        {
            _editorTabs.Remove(_startPage);
            _startPage = null;
            UpdateCodeHeader();
        }
        if (_toolsPage != null && pages.Contains(_toolsPage))
        {
            _editorTabs.Remove(_toolsPage);
            _toolsPage = null;
            UpdateCodeHeader();
        }
        var closing = _editors.Where(kv => pages.Contains(kv.Value.Page)).ToList();
        if (closing.Count == 0) return;
        bool saved = closing.Any(kv => kv.Value.View.IsDirty);
        if (!ConfirmUnsaved(closing, "Fechar abas")) return;
        saved &= closing.All(kv => !kv.Value.View.IsDirty); // descartadas continuam com alteracao
        foreach (var (path, ed) in closing)
        {
            _editors.Remove(path);
            _editorTabs.Remove(ed.Page);
            ed.View.Dispose();
        }
        UpdateCodeHeader();
        if (saved && _root != null)
        {
            SetState("arquivo salvo; atualizando análise…");
            await RunCheck();
        }
    }

    private async Task RefreshOpenFiles()
    {
        if (_backend == null && !EditorMode) return;
        foreach (var (path, ed) in _editors.ToArray())
        {
            if (!FileChangedExternally(path)) continue;
            await ReloadFromDisk(path, ed.View);
        }
    }

    /// <summary>Texto novo do disco; com alteracao nao salva no editor, so avisa (salvar sobrescreve).</summary>
    private async Task ReloadFromDisk(string path, CodeView view)
    {
        if (await ReadSource(path) is not { } src) return;
        RememberFileState(path);
        if (string.Equals(view.SourceText, src.Text, StringComparison.Ordinal)) return;
        if (view.IsDirty) { WarnChangedOutside(path); return; }
        int line = view.CaretLine;
        view.FileEncoding = src.Encoding;
        view.SetText(path, src.Text, src.CodeLines);
        view.Select(Math.Min(line, view.LineCount), 0, 0);
        ForgetBuildDiagnostics(path);
        ApplyFindings(path, view);
    }

    private void WarnChangedOutside(string path) =>
        SetState($"{Path.GetFileName(path)} mudou no disco; salvar vai sobrescrever a versão de fora");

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
        if (CurrentView is not CodeView view || !view.IsDirty) return;
        SaveEditor(view.FilePath, (_editorTabs.Selected!, view));
        UpdateEditorStatus(); // a codificacao pode ter mudado
        if (_root != null)
        {
            SetState("arquivo salvo; atualizando análise…");
            await RunCheck();
        }
        else SetState($"salvo: {view.FilePath}");
    }

    /// <summary>Salva todos os editores com alteracao antes de compilar ou de abrir o navegador.</summary>
    private void SaveAllDirty()
    {
        foreach (var (path, ed) in _editors)
        {
            if (!ed.View.IsDirty) continue;
            SaveEditor(path, ed);
            Log($"[{(EditorMode ? "editor" : "build")}] salvo: {path}");
        }
    }

    /// <summary>Projeto com CMakeLists.txt na raiz: o asmdbg configura e compila com o provedor de ferramentas.</summary>
    private bool IsCMakeProject => _root != null && !IsComProject && File.Exists(Path.Combine(_root, "CMakeLists.txt"));

    /// <summary>Projeto DOS (target = "com" ou "exe" no asmdbg.toml): nasm (-f bin, ou -f obj + linker do asmdbg
    /// no .EXE) e o emulador de DOS do asmdbg.</summary>
    private bool IsComProject => _target is "com" or "exe";
    private string? _target, _comOutput;

    /// <summary>Executar/Sem depurar/Compilar num projeto DOS .COM: monta o .COM ('asmdbg tools build');
    /// Executar e Sem depurar rodam o resultado no emulador de DOS do servidor.</summary>
    private async Task<bool> BuildComAsync(bool clean)
    {
        if (_backend == null || _root == null) return false;
        SaveAllDirty();
        var st = await _backend.Call("tools_status", new { root = _root }) as JsonObject;
        _tools.ApplyStatus(st);
        bool hasNasm = st?["tools"]?.AsArray().Any(t => t?["tool"]?.GetValue<string>() == "nasm" && t?["path"] != null) == true;
        if (!hasNasm)
        {
            var answer = MessageBox.Show(this, "Para compilar falta o NASM.\n\nBaixar agora? Só ele, uma vez só, do lançamento oficial com versão e SHA256 fixos.",
                "Ferramentas", MessageBoxButtons.YesNo, MessageBoxIcon.Question);
            if (answer != DialogResult.Yes) { SetState("compilação cancelada: falta o NASM"); return false; }
            if (!await InstallTools("nasm")) return false;
        }
        _busy = true;
        UpdateButtons();
        try
        {
            lock (_buildLines) _buildLines.Clear();
            SetState(clean ? "limpando e compilando (nasm -f bin)…" : "compilando (nasm -f bin)…");
            int code = await RunAsmdbg($"tools build \"{_root}\"" + (clean ? " --clean" : ""), "[build] ", line => { lock (_buildLines) _buildLines.Add(line); });
            int nErr = ApplyBuildDiagnostics(null);
            if (code != 0)
            {
                SetState($"build falhou (código {code})" + (nErr > 0 ? $": {nErr} erro{(nErr == 1 ? "" : "s")}" : ""));
                bool listed = _buildDiags.Any(d => d.Severity == "error");
                _bottomTabs.Select(listed ? _tabErrors : _tabOutput);
                _toast.Show(listed ? "BUILD FALHOU · VER ERROS" : "BUILD FALHOU · VER SAÍDA", 2400);
                return false;
            }
            SetState(ComBuiltMessage(_comOutput, _root));
            Log("[build] " + ComBuiltMessage(_comOutput));
            return true;
        }
        finally
        {
            _busy = false;
            UpdateButtons();
        }
    }

    public static string ComBuiltMessage(string? output, string? root = null)
    {
        string where = output == null ? "build/" : root != null ? Path.GetRelativePath(root, output).Replace('\\', '/') : output;
        long size = output != null && File.Exists(output) ? new FileInfo(output).Length : -1;
        return $"compilado: {where}" + (size >= 0 ? $" ({size} bytes)" : "");
    }

    /// <summary>tools_status do servidor para o projeto aberto; se faltar ferramenta, oferece o download.
    /// Devolve null quando o usuario recusa ou o download falha.</summary>
    private async Task<JsonObject?> EnsureTools()
    {
        if (_backend == null) return null;
        var st = await _backend.Call("tools_status", new { root = _root }) as JsonObject;
        if (st == null) return null;
        _tools.ApplyStatus(st);
        SetBuildTypeLabel(st["project"]?["build_type"]?.GetValue<string>());
        if (st["ready"]?.GetValue<bool>() == true) return st;
        await OpenTools();
        var missing = string.Join(", ", st["missing_packages"]?.AsArray().Select(x => x?.GetValue<string>()) ?? []);
        long size = st["download_size"]?.GetValue<long>() ?? 0;
        var answer = MessageBox.Show(this,
            $"Para compilar faltam ferramentas: {missing}.\n\nBaixar agora? São {ToolsPanel.Human(size)}, uma vez só, " +
            "de lançamentos oficiais com versão e SHA256 fixos.",
            "Ferramentas", MessageBoxButtons.YesNo, MessageBoxIcon.Question);
        if (answer != DialogResult.Yes) { SetState("compilação cancelada: faltam ferramentas"); return null; }
        if (!await InstallTools()) return null;
        st = await _backend.Call("tools_status", new { root = _root }) as JsonObject;
        _tools.ApplyStatus(st);
        return st?["ready"]?.GetValue<bool>() == true ? st : null;
    }

    /// <summary>Roda 'asmdbg tools install' mostrando o progresso na aba Ferramentas e na Saída.</summary>
    private async Task<bool> InstallTools(string? only = null)
    {
        if (_backend == null || _tools.Installing) return false;
        _tools.Installing = true;
        _busy = true;
        UpdateButtons();
        SetState("ferramentas: baixando…");
        string cmd = "tools install" + (only != null ? " --only " + only : "");
        Log("[ferramentas] asmdbg " + cmd);
        try
        {
            int code = await RunAsmdbg(cmd, "[ferramentas] ", line =>
            {
                _tools.SetProgress(line);
                SetState("ferramentas: " + line);
            });
            SetState(code == 0 ? "ferramentas instaladas" : "ferramentas: falhou (veja a aba Saída)");
            if (code != 0) { _bottomTabs.Select(_tabOutput); _toast.Show("DOWNLOAD FALHOU · VER SAÍDA", 2400); }
            else if (_root != null) await AfterDiskChange(true);   // com o NASM a analise e a lista de funcoes voltam
            return code == 0;
        }
        finally
        {
            _tools.Installing = false;
            _busy = false;
            UpdateButtons();
            await _tools.Reload(_root);
        }
    }

    /// <summary>Outro comando do asmdbg.exe (o mesmo do servidor), saida linha a linha na aba Saida.</summary>
    private async Task<int> RunAsmdbg(string args, string prefix, Action<string>? onLine = null)
    {
        var psi = _backend!.AsmdbgCommand(args);
        if (args.StartsWith("servers ")) psi.Environment["PATH"] = ServerCatalog.SearchPath(); // o SDK pode ter sido instalado agora
        using var proc = Process.Start(psi) ?? throw new InvalidOperationException("nao consegui iniciar o asmdbg.exe");
        void Line(string? text)
        {
            if (string.IsNullOrEmpty(text)) return;
            BeginInvoke(() => { Log(prefix + text); onLine?.Invoke(text); });
        }
        proc.OutputDataReceived += (_, ev) => Line(ev.Data);
        proc.ErrorDataReceived += (_, ev) => Line(ev.Data);
        proc.BeginOutputReadLine();
        proc.BeginErrorReadLine();
        await proc.WaitForExitAsync();
        await Task.Delay(50);   // ultimas linhas chegam pelo BeginInvoke
        return proc.ExitCode;
    }

    /// <summary>Configura (se preciso) e compila com o provedor de ferramentas; clean = apaga a
    /// pasta de build e configura do zero ('asmdbg tools build --clean').
    /// Depois aponta o executavel para o que saiu da pasta de build.</summary>
    private async Task<bool> BuildAsync(bool clean)
    {
        var st = await EnsureTools();
        if (st == null || _root == null) return false;
        _busy = true;
        UpdateButtons();
        try
        {
            var proj = st["project"] as JsonObject;
            string buildDir = proj?["build_dir"]?.GetValue<string>() ?? Path.Combine(_root, "cmake-build-debug");
            _buildLines.Clear();
            if (!clean && proj?["configured"]?.GetValue<bool>() != true)
            {
                SetState("configurando (cmake -G Ninja)…");
                Log($"[build] configurando {buildDir}");
                int code = await RunAsmdbg($"tools configure \"{_root}\"" + (_buildType == "Release" ? " --release" : ""), "[build] ", line => { _buildLines.Add(line); SetState("configurando… " + Clip(line)); });
                if (code != 0) { ApplyBuildDiagnostics(buildDir); return Failed($"configure falhou (código {code})"); }
            }
            SetState(clean ? "limpando e compilando…" : "compilando…");
            int exitCode = clean
                ? await RunAsmdbg($"tools build \"{_root}\" --clean" + (_buildType == "Release" ? " --release" : ""), "[build] ",
                    line => { lock (_buildLines) _buildLines.Add(line); SetState("limpando e compilando… " + Clip(line)); })
                : await RunCMakeBuild(st, buildDir);
            int nErr = ApplyBuildDiagnostics(buildDir);
            if (exitCode != 0) return Failed($"build falhou (código {exitCode})" + (nErr > 0 ? $": {nErr} erro{(nErr == 1 ? "" : "s")}" : ""));
            string? exe = PickBuiltExe(buildDir, _program);
            if (exe != null && _backend != null && !string.Equals(exe, _program, StringComparison.OrdinalIgnoreCase))
            {
                // executavel novo ou de outra pasta de build: so troca o programa (breakpoints ficam)
                _program = exe;
                await _backend.Call("set_program", new { program = exe });
                Log($"[build] executável: {exe}");
            }
            SetState(clean ? "limpeza e compilação concluídas" : "compilação concluída");
            Log("[build] concluído; iniciando aplicação…");
            return true;
        }
        finally
        {
            _busy = false;
            UpdateButtons();
        }

        bool Failed(string msg)
        {
            SetState(msg);
            bool listed = _buildDiags.Any(d => d.Severity == "error");
            _bottomTabs.Select(listed ? _tabErrors : _tabOutput);
            _toast.Show(listed ? "BUILD FALHOU · VER ERROS" : "BUILD FALHOU · VER SAÍDA", 2400);
            return false;
        }
    }

    /// <summary>cmake --build com as ferramentas do asmdbg no PATH; devolve o codigo de saida.</summary>
    private async Task<int> RunCMakeBuild(JsonObject st, string buildDir)
    {
        Log($"[build] cmake --build {buildDir}");
        var start = new ProcessStartInfo(st["cmake"]!.GetValue<string>())
        {
            WorkingDirectory = _root, UseShellExecute = false, RedirectStandardOutput = true, RedirectStandardError = true, CreateNoWindow = true,
        };
        start.ArgumentList.Add("--build");
        start.ArgumentList.Add(buildDir);
        string prefix = st["path_prefix"]?.GetValue<string>() ?? "";
        start.Environment["PATH"] = prefix + Path.PathSeparator + (Environment.GetEnvironmentVariable("PATH") ?? "");
        using var process = Process.Start(start) ?? throw new InvalidOperationException("Não foi possível iniciar o CMake.");
        Task stdout = ForwardBuildOutput(process.StandardOutput, "[build] ");
        Task stderr = ForwardBuildOutput(process.StandardError, "[build] ");
        await process.WaitForExitAsync();
        await Task.WhenAll(stdout, stderr);
        return process.ExitCode;
    }

    /// <summary>Le a saida do build (E2): aba Erros, selos na arvore e marcas nos editores. Devolve o numero de erros.</summary>
    private int ApplyBuildDiagnostics(string? buildDir)
    {
        List<string> lines;
        lock (_buildLines) lines = [.. _buildLines];
        _buildDiags = BuildDiagnostics.Parse(lines, _root, buildDir);
        var texts = new Dictionary<string, string?>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < _buildDiags.Count; i++)
        {
            var d = _buildDiags[i];
            if (d.Line > 0 || d.File == null || d.Symbol == null) continue;
            if (!texts.TryGetValue(d.File, out var text))
                texts[d.File] = text = File.Exists(d.File) ? File.ReadAllText(d.File) : null;
            int line = text != null ? BuildDiagnostics.SymbolLine(text, d.Symbol) : 0;
            if (line > 0) { var nd = d with { Line = line }; nd.Notes.AddRange(d.Notes); _buildDiags[i] = nd; }
        }
        ShowBuildDiagnostics();
        return _buildDiags.Count(d => d.Severity == "error");
    }

    /// <summary>Arquivo salvo ou recarregado: os erros do build anterior nele ja nao valem (o build seguinte confere).</summary>
    private void ForgetBuildDiagnostics(string path)
    {
        if (EditorMode) return; // o language server manda os novos
        var rest = BuildDiagnostics.WithoutFile(_buildDiags, path);
        if (rest.Count == _buildDiags.Count) return;
        _buildDiags = rest;
        ShowBuildDiagnostics();
    }

    private void ShowBuildDiagnostics()
    {
        var rows = new List<GridRow>();
        foreach (var d in _buildDiags.OrderBy(d => NeonGrid.SeverityRank(d.Severity)))
        {
            string where = d.File == null ? "" : (OpenFolder is { } folder && d.File.StartsWith(folder, StringComparison.OrdinalIgnoreCase)
                ? Path.GetRelativePath(folder, d.File).Replace('\\', '/') : d.File) + (d.Line > 0 ? $":{d.Line}" : "");
            string msg = d.Message + (d.Notes.Count > 0 ? "  (" + string.Join("; ", d.Notes) + ")" : "");
            rows.Add(new GridRow("", where, msg) { Tag = d, Severity = d.Severity, CellFore = [null, d.File == null ? Theme.Dim : Theme.Mut, null] });
        }
        _errors.SetRows(rows);
        int errors = _buildDiags.Count(d => d.Severity == "error");
        _tabErrors.Badge = _buildDiags.Count > 0 ? _buildDiags.Count.ToString(System.Globalization.CultureInfo.InvariantCulture) : null;
        _tabErrors.BadgeColor = errors > 0 ? Theme.Err : Theme.Warn;
        _bottomTabs.Refresh(_tabErrors);
        foreach (var (path, ed) in _editors) { ApplyBuildErrors(path, ed.View); ed.View.Invalidate(); }
    }

    // ───────────────────────── analise ao digitar (E6) ─────────────────────────
    private System.Windows.Forms.Timer? _liveTimer;
    private bool _liveRunning;

    /// <summary>Depois de ~1 s sem digitar, analisa o projeto com o texto dos editores ainda nao salvos.</summary>
    private void ScheduleLiveCheck()
    {
        if (_root == null) return;
        if (_liveTimer == null)
        {
            _liveTimer = new System.Windows.Forms.Timer { Interval = 1000 };
            _liveTimer.Tick += async (_, _) => { _liveTimer.Stop(); await LiveCheck(); };
        }
        _liveTimer.Stop();
        _liveTimer.Start();
    }

    private async Task LiveCheck()
    {
        if (_backend == null || _root == null || LicenseBlocks) return;
        // com o programa rodando o servidor esta ocupado; tenta de novo depois
        if (_busy || _run == RunState.Running || _liveRunning) { ScheduleLiveCheck(); return; }
        // .c tambem (C10a: o gcc julga o C); um .h so conta depois de salvo
        var texts = _editors.Where(kv => kv.Value.View.IsDirty
                && (kv.Value.View.IsAsm || kv.Key.EndsWith(".c", StringComparison.OrdinalIgnoreCase)))
            .ToDictionary(kv => kv.Key, kv => kv.Value.View.SourceText);
        if (texts.Count == 0) return;
        _liveRunning = true;
        try
        {
            var res = await _backend.Call("check", new { texts }) as JsonObject;
            ApplyCheckResult(res);
            _statusView.Set(state: "análise ao digitar: " + ActiveFindings.Count() + " achado(s)");
        }
        catch (BackendException ex) { _statusView.Set(state: "análise ao digitar: " + Clip(ex.Message.Split('\n')[0])); }
        finally { _liveRunning = false; }
    }

    // ───────────────────────── arquivo mudou no disco (E6) ─────────────────────────
    private FileSystemWatcher? _watcher;

    private void WatchProject(string? root)
    {
        _watcher?.Dispose();
        _watcher = null;
        if (root == null || !Directory.Exists(root)) return;
        _watcher = new FileSystemWatcher(root) { IncludeSubdirectories = true, NotifyFilter = NotifyFilters.LastWrite | NotifyFilters.FileName | NotifyFilters.Size };
        _watcher.Changed += (_, e) => QueueChanged(e.FullPath);
        _watcher.Renamed += (_, e) => QueueChanged(e.FullPath);
        _watcher.EnableRaisingEvents = true;
    }

    private readonly System.Collections.Concurrent.ConcurrentQueue<string> _changed = new();
    private int _changedPosted;

    /// <summary>Do thread do watcher para o da janela, juntando os eventos: um `npm install` manda dezenas de milhares.</summary>
    private void QueueChanged(string path)
    {
        _changed.Enqueue(path);
        if (Interlocked.Exchange(ref _changedPosted, 1) == 1) return;
        try
        {
            BeginInvoke(() =>
            {
                Interlocked.Exchange(ref _changedPosted, 0);
                var paths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
                while (_changed.TryDequeue(out var p)) paths.Add(p);
                foreach (string p in paths) ReloadIfChanged(p);
            });
        }
        catch (InvalidOperationException) { Interlocked.Exchange(ref _changedPosted, 0); } // sem janela (abrindo ou fechando)
    }

    /// <summary>Arquivo aberto alterado fora do asmdbg: sem alteracao no editor recarrega (mantem a linha);
    /// com alteracao avisa (salvar sobrescreve).</summary>
    private void ReloadIfChanged(string path)
    {
        string full;
        try { full = Path.GetFullPath(path); } catch (Exception) { return; }
        if (!_editors.TryGetValue(full, out var ed)) return;
        string disk;
        System.Text.Encoding encoding;
        try { (disk, encoding) = TextFile.Read(full); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return; }           // ainda sendo gravado: o proximo evento pega
        var view = ed.View;
        if (disk == view.SourceText) return;      // o proprio Salvar
        if (view.IsDirty)
        {
            WarnChangedOutside(full);
            return;
        }
        int line = view.CaretLine;
        view.FileEncoding = encoding;
        view.SetText(full, disk, view.CodeLines);
        view.MarkSaved();
        ForgetBuildDiagnostics(full);
        view.Select(Math.Min(line, disk.Split('\n').Length), 0, 0);
        ApplyFindings(full, view);
        SetState($"{Path.GetFileName(full)} recarregado (mudou no disco)");
    }

    private void ApplyBuildErrors(string path, CodeView view)
    {
        view.BuildErrors.Clear();
        view.Diagnostics = _servers?.DiagnosticsOf(path) ?? [];
        if (EditorMode) return;
        foreach (var d in _buildDiags)
        {
            if (d.File == null || d.Line <= 0 || !string.Equals(Path.GetFullPath(d.File), path, StringComparison.OrdinalIgnoreCase)) continue;
            if (!view.BuildErrors.TryGetValue(d.Line, out var list)) view.BuildErrors[d.Line] = list = [];
            list.Add((d.Severity, (d.Severity == "error" ? "build: " : "build (aviso): ") + d.Message + (d.Notes.Count > 0 ? "\n   " + string.Join("\n   ", d.Notes) : "")));
        }
    }

    private async Task JumpToBuildError()
    {
        if (_errors.SelectedRow?.Tag is not BuildDiag d || d.File == null) return;
        if (!File.Exists(d.File)) { SetState("arquivo não encontrado: " + d.File); return; }
        var view = await OpenFile(d.File, 0);
        if (view == null) return;
        if (d.Line > 0) view.Select(d.Line, Math.Max(0, d.Col - 1), 0);
        view.Focus();
    }

    private void SetBuildTypeLabel(string? bt)
    {
        _buildType = bt == "Release" ? "Release" : "Debug";
        _btnBuildType.Label = _buildType;
        _top.Refresh(relayout: true);
    }

    /// <summary>Alterna Debug/Release (gravado no projeto); o proximo Executar usa a pasta de build da configuracao.</summary>
    private async Task ToggleBuildType()
    {
        if (_backend == null || _root == null) return;
        var st = await _backend.Call("build_type", new { build_type = _buildType == "Debug" ? "Release" : "Debug" }) as JsonObject;
        SetBuildTypeLabel(st?["project"]?["build_type"]?.GetValue<string>());
        _tools.ApplyStatus(st);
        Log($"[build] configuração: {_buildType} ({st?["project"]?["build_dir"]?.GetValue<string>() ?? "pasta definida no primeiro build"})");
        SetState($"configuração {_buildType}: o próximo Executar compila nela");
    }

    private static string Clip(string line) => line.Length > 70 ? line[..70] : line;

    /// <summary>Executavel que o build gerou: o de mesmo nome do atual, senao o mais novo da pasta.</summary>
    internal static string? PickBuiltExe(string buildDir, string? current)
    {
        if (!Directory.Exists(buildDir)) return null;
        if (current != null)
        {
            string same = Path.Combine(buildDir, Path.GetFileName(current));
            if (File.Exists(same)) return same;
        }
        return Directory.GetFiles(buildDir, "*.exe", SearchOption.TopDirectoryOnly)
            .OrderByDescending(File.GetLastWriteTimeUtc).FirstOrDefault();
    }

    private async Task RebuildProject()
    {
        if (_root == null || !await RequireLicense()) return;
        if (IsComProject) { await BuildComAsync(clean: true); return; }
        if (!IsCMakeProject)
        {
            MessageBox.Show(this, "Este projeto não tem CMakeLists.txt na pasta: não há o que compilar pelo asmdbg.",
                "Limpar e compilar", MessageBoxButtons.OK, MessageBoxIcon.Information);
            return;
        }
        // mesmo com o programa ja terminado: o gdb da sessao segura o executavel, que vai ser apagado
        await ReleaseProgram();
        SaveAllDirty();
        if (await BuildAsync(clean: true)) await Exec("run");
    }

    /// <summary>Executar (como o Debug de uma IDE): salva, compila o que mudou e so entao executa.
    /// Sem CMakeLists.txt (asmdbg.toml, so executavel) executa direto, como antes.</summary>
    private async Task RunWithBuild()
    {
        if (!await RequireLicense()) return;
        if (IsComProject)
        {
            await StopSessionForBuild();
            if (!await BuildComAsync(clean: false)) return;
            await Exec("run");
            return;
        }
        if (IsCMakeProject)
        {
            await StopSessionForBuild();
            SaveAllDirty();
            if (!await BuildAsync(clean: false)) return;
        }
        if (_program == null) { SetState("sem executável para rodar"); return; }
        await Exec("run");
    }

    /// <summary>Executar sem depurar (Ctrl+F5): compila o que mudou e roda o programa no console dele,
    /// sem o gdb; o codigo de saida chega pelo evento program_exited.</summary>
    private async Task RunNoDebug()
    {
        if (_backend == null || !await RequireLicense()) return;
        if (IsComProject)
        {
            await StopSessionForBuild();
            if (!await BuildComAsync(clean: false)) return;
            ShowDosScreen();
            await ApplyDosSpeed();
            await _backend.Call("run_nodebug");
            Log($"[programa] {Path.GetFileName(_program)} no emulador de DOS (sem depurar)");
            SetState("executando sem depurador (Tela DOS)…");
            _dosScreen?.SetState("executando sem depurador");
            StartDosPolling();
            return;
        }
        if (IsCMakeProject)
        {
            await StopSessionForBuild();
            SaveAllDirty();
            if (!await BuildAsync(clean: false)) return;
        }
        if (_program == null) { SetState("sem executável para rodar"); return; }
        var res = await _backend.Call("run_nodebug") as JsonObject;
        string args = ArgLine.Join(res?["args"]?.AsArray().Select(a => a?.GetValue<string>() ?? "") ?? []);
        Log($"[programa] {Path.GetFileName(_program)} {args}  (pasta: {res?["cwd"]?.GetValue<string>()}, pid {res?["pid"]})");
        SetState("executando sem depurador (console do programa)…");
    }

    /// <summary>Argumentos e pasta de trabalho do programa (.asmdbg/run.toml).</summary>
    private async Task RunSettings()
    {
        if (_backend == null) return;
        var cur = await _backend.Call("run_settings") as JsonObject;
        var args = cur?["args"]?.AsArray().Select(a => a?.GetValue<string>() ?? "").ToList() ?? [];
        using var dlg = new RunSettingsDialog(args, cur?["workdir"]?.GetValue<string>() ?? "", cur?["effective_cwd"]?.GetValue<string>() ?? "?",
            async (a, wd) =>
            {
                try { await _backend.Call("run_settings", new { args = a, workdir = wd, save = true }); return null; }
                catch (BackendException ex) { return ex.Message; }
            });
        if (dlg.ShowDialog(this) == DialogResult.OK) { Log($"[programa] argumentos: {ArgLine.Join(dlg.SavedArgs ?? [])}"); SetState("execução: argumentos salvos"); }
    }

    /// <summary>O executavel em depuracao fica travado: o linker nao consegue sobrescreve-lo.</summary>
    private async Task StopSessionForBuild()
    {
        if (_backend == null || (!_stopped && !_busy)) return;
        await Exec("kill");
    }

    /// <summary>Fecha a sessao do depurador, com o programa vivo ou ja terminado, sem avisar "encerrado" a toa.</summary>
    private async Task ReleaseProgram()
    {
        if (_backend == null) return;
        if (_stopped || _busy) { await Exec("kill"); return; }
        _killing = true;
        try { await _backend.Call("kill"); }
        finally { _killing = false; }
    }

    private async Task ForwardBuildOutput(StreamReader reader, string prefix)
    {
        while (await reader.ReadLineAsync() is { } line)
        {
            lock (_buildLines) _buildLines.Add(line);
            Log(prefix + line);
            SetState("compilando… " + Clip(line));
        }
    }

    /// <summary>Menu ☰, aberto embaixo do botao dele.</summary>
    private Task ShowHomeMenu(BarButton button)
    {
        var menu = Theme.MakeMenu();
        menu.Items.Add("Tela inicial (projetos recentes)", null, async (_, _) => await Guard(ShowStart));
        menu.Items.Add("Configurações…", null, (_, _) => ShowSettings());
        menu.Items.Add("Language servers…", null, (_, _) => ShowLanguageServers());
        if (LicenseDialog.Required(_license)) menu.Items.Add("Licença…", null, async (_, _) => await Guard(() => ShowLicense()));
        menu.Items.Add(new ToolStripSeparator());
        if (UpdateDialog.HasChannel(_update)) menu.Items.Add(UpdateMenuText(_update), null, (_, _) => OpenUpdate());
        menu.Items.Add("Sobre o asmdbg…", null, async (_, _) => await Guard(ShowAbout));
        menu.Closed += (_, _) => BeginInvoke(menu.Dispose);
        menu.Show(_top, new Point(button.Bounds.Left, button.Bounds.Bottom));
        return Task.CompletedTask;
    }

    private void ShowSettings()
    {
        using var dlg = new SettingsDialog(UpdateDialog.HasChannel(_update));
        dlg.ShowDialog(this);
    }

    private async Task ShowAbout()
    {
        // com o programa rodando o servidor so responde na proxima parada: vale o ultimo estado conhecido
        JsonObject? status = _tools.Current;
        try { if (_backend != null && !_busy && _run != RunState.Running) status = await _backend.Call("tools_status") as JsonObject; }
        catch (BackendException ex) { Log("[asmdbg] ferramentas: " + ex.Message); }
        using var dlg = new AboutDialog(BootOverlay.Version, _backend?.CoreVersion, status, LicenseDialog.Summary(_license));
        dlg.ShowDialog(this);
    }

    /// <summary>Tela inicial (projetos recentes) como aba do editor.</summary>
    private Task ShowStart()
    {
        _start.Reload();
        _startPage ??= _editorTabs.Add("Início", _start);
        _editorTabs.Select(_startPage);
        UpdateCodeHeader();
        return Task.CompletedTask;
    }

    /// <summary>Aba Ferramentas no lugar dos editores (como a Docs).</summary>
    private async Task OpenTools()
    {
        _toolsPage ??= _editorTabs.Add("Ferramentas", _tools);
        _editorTabs.Select(_toolsPage);
        UpdateCodeHeader();
        await _tools.Reload(_root);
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
        if (cmd == "kill" && _flowRecording && !_flowFinishing)
        {
            // Parar durante a gravacao: salva o que foi gravado e abre no TimeFlow antes de encerrar
            await StopFlowRecording();
            return;
        }
        if (cmd == "kill")
        {
            // a parada que o interrupt provoca chega antes do kill: nao pode reabrir o estado
            _killing = true;
            try
            {
                if (_busy) await _backend.Call("interrupt");
                await _backend.Call("kill");
            }
            finally { _killing = false; }
            Stopped(null);
            SetState("processo encerrado");
            _toast.Show("PROCESSO ENCERRADO");
            return;
        }
        _busy = true;
        _stopped = false;
        SetRun(RunState.Running);
        UpdateButtons();
        SetState(cmd == "run" ? "iniciando…" : "executando…");
        if (cmd == "run")
        {
            _libs.Clear();
            _explain.SetBlocks([new DocBlock("Nenhum crash nesta execução.", Theme.Ui, Theme.Mut)]);
            _tabExplain.Text = "Explicação do crash";
            _bottomTabs.Refresh(_tabExplain);
            _steps = 0;
        }
        if (cmd is "step" or "next" or "stepi" or "nexti" or "finish") _steps++;
        _statusView.Set(steps: _steps);
        if (IsComProject)
        {
            if (cmd == "run" || _dosScreen == null || _dosScreen.IsDisposed) ShowDosScreen();
            if (cmd == "run") await ApplyDosSpeed();
            _dosScreen?.SetState("executando");
            StartDosPolling();
        }
        try
        {
            var res = await _backend.Call(cmd) as JsonObject;
            HandleStop(res);
        }
        finally
        {
            if (IsComProject) await RefreshDosScreen(final: true);
            _busy = false;
            if (_run == RunState.Running) SetRun(_stopped ? RunState.Stopped : RunState.None);
            UpdateButtons();
        }
        await AfterRunForFlow();
    }

    private async Task Pause()
    {
        if (_backend != null) await _backend.Call("interrupt");
    }

    private bool _killing;

    private void HandleStop(JsonObject? res)
    {
        if (res == null || _killing) return;
        string reason = res["reason"]?.GetValue<string>() ?? "?";
        bool exited = res["exited"]?.GetValue<bool>() ?? false;
        if (exited)
        {
            Stopped(null);
            if (IsComProject) _dosScreen?.SetState($"terminou (código {res["exit_code"]})");
            string sig = res["signal"]?.GetValue<string>() ?? "";
            SetState(reason == "exited-signalled" ? $"terminou por {sig}" : $"terminou (código {res["exit_code"]})");
            Log($"[asmdbg] programa terminou: {reason} {sig}");
            _toast.Show(reason == "exited-signalled" ? $"TERMINOU POR {sig}" : $"TERMINOU · CÓDIGO {res["exit_code"]}");
            return;
        }
        _stopped = true;
        string what = reason switch
        {
            "breakpoint-hit" => "parado no breakpoint",
            "end-stepping-range" => "parado (passo)",
            "function-finished" => "saiu da função",
            "signal-received" when res["crashed"]?.GetValue<bool>() != true => "pausado",
            "signal-received" => $"sinal {res["signal"]} ({res["meaning"]})",
            "watchpoint-trigger" => "watchpoint disparou",
            _ => "parado: " + reason,
        };
        // X4 (DOS): voltar no tempo, breakpoint de INT e watchpoint dizem o que aconteceu
        if (res["reverse"] != null)
            what = reason switch { "watchpoint-trigger" => "voltou até a última escrita", "breakpoint-hit" => "voltou até o breakpoint", _ => "voltou no tempo" };
        else if (res["intbreak"] is JsonObject ib) what = "parado antes do " + ib["text"]?.GetValue<string>();
        if ((res["watch"] != null || res["intbreak"] != null || res["reverse"] != null) && res["meaning"] is JsonNode mn)
            Log("[asmdbg] " + mn.GetValue<string>());
        SetState(what);
        if (IsComProject) _dosScreen?.SetState(what);
        // SIGINT/SIGTRAP do Pausar nao sao crash: vale o "crashed" do backend
        bool crash = res["crashed"]?.GetValue<bool>() == true || res["explanation"] is JsonObject;
        SetRun(crash ? RunState.Crash : RunState.Stopped);
        if (res["state"] is JsonObject st) ShowState(st, reason == "breakpoint-hit");
        if (res["explanation"] is JsonObject ex)
        {
            ShowExplanation(ex["text"]!.GetValue<string>());
            _bottomTabs.Select(_tabExplain);
            _tabExplain.Text = "Explicação do crash ●";
            _bottomTabs.Refresh(_tabExplain);
        }
        if (crash)
        {
            _shell.Glitch();
            _toast.Show("CRASH DETECTADO · VER EXPLICAÇÃO", 2200);
        }
        else if (res["reverse"] != null) _toast.Show($"VOLTOU · {LocationText()}");
        else if (res["intbreak"] is JsonObject ib2) _toast.Show($"{ib2["text"]?.GetValue<string>()?.ToUpperInvariant()} · {LocationText()}");
        else if (reason == "breakpoint-hit") _toast.Show($"BREAKPOINT · {LocationText()}");
        else if (reason == "watchpoint-trigger") _toast.Show($"WATCHPOINT · {LocationText()}");
        else if (reason == "function-finished") _toast.Show($"SAIU DA FUNÇÃO · {LocationText()}");
        else if (reason == "signal-received") _toast.Show("PAUSADO");
    }

    private string LocationText() => _curFile != null ? $"{Path.GetFileName(_curFile)}:{_curLine}" : "";

    /// <summary>Explicacao do gdb/explain.py: primeira linha como titulo, o resto como texto.</summary>
    private void ShowExplanation(string text)
    {
        var lines = text.Replace("\r\n", "\n").Split('\n');
        var blocks = new List<DocBlock>();
        for (int i = 0; i < lines.Length; i++)
        {
            string l = lines[i];
            if (i == 0)
            {
                // titulo em Orbitron; o endereco fica em monoespacada (0x... legivel)
                int at = l.IndexOf(" em 0x", StringComparison.Ordinal);
                blocks.Add(new DocBlock((at > 0 ? l[..at] : l).ToUpperInvariant(), Theme.TitleBig, Theme.Err));
                if (at > 0) blocks.Add(new DocBlock(l[(at + 1)..], Theme.UiBold, Theme.Err));
            }
            else if (l.Trim().Length == 0) blocks.Add(new DocBlock("", Theme.UiTiny, Theme.Mut));
            else blocks.Add(new DocBlock(l, Theme.Ui, l.StartsWith("  ", StringComparison.Ordinal) ? Theme.Mut : Theme.Ink, SpaceBefore: i == 1 ? 6 : 0));
        }
        _explain.SetBlocks(blocks);
    }

    private void Stopped(JsonObject? _)
    {
        _stopped = false;
        SetRun(RunState.None);
        foreach (var ed in _editors.Values) { ed.View.SetCurrentLine(-1, false); ed.View.SetRegisterValues(null, null); }
        _lastGp = null;
        _lastXmm = null;
        _regMap?.SetValues(null);
        _lastVectors = null;
        _curFile = null;
        _curLine = 0;
        _statusView.Set(rsp: "", rspBad: false, loc: "");
        // paineis de execucao voltam ao estado "sem processo" (antes ficava a ultima parada)
        _registers.Clear();
        _tower.SetCells([]);
        _frames.Clear();
        _vars.Clear(VariablesPanel.IdleText);
        _stack.Clear();
        _disasm.Clear();
        _paneStack.Note = "";
        _prevEflags = null;
        _prevXmm.Clear();
        UpdateButtons();
    }

    private Dictionary<string, long>? _lastGp;
    private Dictionary<string, VectorValue>? _lastVectors;
    private RegisterMapForm? _regMap;

    /// <summary>Uma janela so (fica aberta ao lado do codigo; os valores acompanham as paradas).</summary>
    private Task OpenRegisterMap()
    {
        if (_regMap == null || _regMap.IsDisposed)
        {
            _regMap = new RegisterMapForm(_lastGp, _lastVectors);
            _regMap.Show(this);
        }
        else
        {
            if (_regMap.WindowState == FormWindowState.Minimized) _regMap.WindowState = FormWindowState.Normal;
            _regMap.Activate();
        }
        return Task.CompletedTask;
    }
    private Dictionary<string, double>? _lastXmm;

    private async void ShowState(JsonObject st, bool hit = false)
    {
        if (st["arch"]?.GetValue<string>() == "x86-16")
        {
            _vars.Clear("Programas DOS não têm variáveis do C.");
            await ShowDosState(st, hit);
            return;
        }
        _tower.SpName = "rsp";
        _paneStack.Title = "Pilha · RSP";
        // registradores em blocos
        var regs = new List<RegisterView.Reg>();
        long? eflags = null;
        var gp = new Dictionary<string, long>(StringComparer.OrdinalIgnoreCase);
        string ripExtra = "";
        if (st["location"] is JsonObject l0 && l0["file"] != null) ripExtra = $"{Path.GetFileName(l0["file"]!.GetValue<string>())}:{l0["line"]}";
        foreach (var r in st["registers"]?.AsArray() ?? [])
        {
            string name = r!["name"]!.GetValue<string>();
            long v = ToLong(r["value"]);
            gp[name] = v;
            string extra = name switch
            {
                "rsp" => $"mod16 = {v & 15}",
                "eflags" => Flags(v),
                "rip" => ripExtra,
                _ => v is >= 0 and < 0x10000 ? v.ToString(CultureInfo.InvariantCulture) : "",
            };
            if (name == "eflags") eflags = v;
            regs.Add(new RegisterView.Reg(name, v, extra, r["changed"]?.GetValue<bool>() == true));
        }
        var xmm = new List<RegisterView.Xmm>();
        var xmm0 = new Dictionary<string, double>(StringComparer.OrdinalIgnoreCase);
        foreach (var x in st["xmm"]?.AsArray() ?? [])
        {
            string name = x!["name"]!.GetValue<string>();
            double[] fl = x["floats"]!.AsArray().Select(f => f!.GetValue<double>()).ToArray();
            bool changed = _prevXmm.TryGetValue(name, out var old) && !old.SequenceEqual(fl);
            _prevXmm[name] = fl;
            if (fl.Length > 0) xmm0[name] = fl[0];
            xmm.Add(new RegisterView.Xmm(name, fl, changed));
        }
        long? rsp = st["rsp"] == null ? null : ToLong(st["rsp"]);
        bool misaligned = st["misaligned"]?.GetValue<bool>() == true;
        _registers.SetState(regs, xmm, eflags, _prevEflags, rsp, misaligned);
        _prevEflags = eflags;
        _lastGp = gp;
        _lastXmm = xmm0;
        _lastVectors = new Dictionary<string, VectorValue>(StringComparer.OrdinalIgnoreCase);
        foreach (var v in st["vectors"]?.AsArray() ?? [])
            if (VectorValue.Parse(v?["hex"]?.GetValue<string>()) is { } value) _lastVectors[v!["name"]!.GetValue<string>()] = value;
        if (_regMap is { IsDisposed: false }) _regMap.SetValues(gp, _lastVectors);
        foreach (var ed in _editors.Values) ed.View.SetRegisterValues(gp, xmm0);
        if (rsp != null)
        {
            long m = rsp.Value & 15;
            _statusView.Set(rsp: $"RSP mod 16 = {m}", rspBad: misaligned || (m != 0 && m != 8));
            _paneStack.Note = Hex12(rsp.Value);
        }
        // pilha de chamadas
        var frames = new List<GridRow>();
        foreach (var f in st["frames"]?.AsArray() ?? [])
        {
            var row = new GridRow(f!["level"]!.ToString(), f["func"]?.GetValue<string>() ?? "??", f["where"]?.GetValue<string>() ?? "", Hex12(ToLong(f["addr"])))
            {
                CellFore = [null, null, Theme.Mut, Theme.Dim],
                Current = frames.Count == 0,
            };
            if (f["file"] != null && f["line"] != null) row.Tag = (f["file"]!.GetValue<string>(), f["line"]!.GetValue<int>());
            frames.Add(row);
        }
        _frames.SetRows(frames);
        await Guard(() => _vars.Load(0));   // os erros do servidor ficam no proprio painel
        // disassembly
        var dis = new List<GridRow>();
        foreach (var d in st["disassembly"]?.AsArray() ?? [])
        {
            bool cur = d!["current"]?.GetValue<bool>() == true;
            dis.Add(new GridRow(cur ? "▶" : "", Hex12(ToLong(d["addr"])), d["text"]!.GetValue<string>(), d["src"]?.GetValue<string>() ?? "")
            { Current = cur, CellFore = [Theme.Acc, Theme.Mut, null, Theme.Dim] });
        }
        _disasm.SetRows(dis);
        int curIdx = dis.FindIndex(r => r.Current);
        if (curIdx >= 0) _disasm.EnsureVisible(Math.Min(dis.Count - 1, curIdx + 4));
        // pilha em memoria + torre
        var stack = new List<GridRow>();
        var cells = new List<StackTower.Cell>();
        foreach (var q in st["stack"]?.AsArray() ?? [])
        {
            long a = ToLong(q!["addr"]);
            bool al = q["aligned16"]?.GetValue<bool>() == true;
            string note = q["note"]?.GetValue<string>() ?? "";
            string frame = q["frame"]?.GetValue<string>() ?? "";
            long off = a - (rsp ?? a);
            stack.Add(new GridRow(Hex12(a), Hex(ToLong(q["value"])), $"+{off}", al ? "16 ✓" : "", frame, note)
            {
                Current = off == 0,
                CellFore = [Theme.Mut, null, null, Theme.Ok, null, note.StartsWith("retorno", StringComparison.Ordinal) ? Theme.Warn : Theme.Mut],
            });
            cells.Add(new StackTower.Cell(off, ToLong(q["value"]), note, frame, al));
        }
        _stack.SetRows(stack);
        _tower.SetCells(cells);
        await ShowLocation(st, hit);
    }

    /// <summary>Linha atual no editor e na barra de status (o editor do local atual nao e zerado: guarda a
    /// linha anterior para os valores).</summary>
    private async Task ShowLocation(JsonObject st, bool hit)
    {
        string? locFile = st["location"] is JsonObject lf && lf["file"] != null ? Path.GetFullPath(lf["file"]!.GetValue<string>()) : null;
        foreach (var (p, ed) in _editors)
            if (!string.Equals(p, locFile, StringComparison.OrdinalIgnoreCase)) ed.View.SetCurrentLine(-1, false);
        if (st["location"] is JsonObject loc && loc["file"] != null)
        {
            string file = loc["file"]!.GetValue<string>();
            int line = loc["line"]!.GetValue<int>();
            _curFile = Path.GetFullPath(file);
            _curLine = line;
            _statusView.Set(loc: $"{Path.GetFileName(file)}:{line}" + (loc["text"] != null ? $"   {loc["text"]}" : ""));
            if (File.Exists(file))
            {
                try
                {
                    var view = await OpenFile(file, 0);
                    view?.SetCurrentLine(line);
                    if (hit) view?.FlashHit();
                    UpdateCodeHeader();
                }
                catch (Exception ex) { Log("erro: " + ex.Message); }
            }
        }
        else
        {
            _curFile = null;
            _curLine = 0;
            _statusView.Set(loc: st["cs_ip"]?.GetValue<string>() ?? (st["pc"] != null ? Hex(ToLong(st["pc"])) : ""));
        }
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

    private static readonly Regex AsmTok = new(@"(?<sp>\s+)|(?<num>\b(?:0x[0-9a-fA-F]+|\d+)\b)|(?<id>[A-Za-z_.$@?][\w.$@?]*)|(?<o>.)", RegexOptions.Compiled);
    private static readonly Regex AsmReg = new(@"^(r[a-d]x|r[sd]i|r[sb]p|rip|r\d{1,2}[dwb]?|e[a-d]x|e[sd]i|e[sb]p|[a-d][xlh]|[sd]il|[sb]pl|[sd]i|[sb]p|[xy]mm\d{1,2})$", RegexOptions.Compiled | RegexOptions.IgnoreCase);

    /// <summary>Coluna "Instrução" do disassembly com o mesmo realce do editor.</summary>
    private static bool PaintAsmCell(Graphics g, Rectangle r, GridRow row, int col, Color fore)
    {
        if (col != 2) return false;
        string text = row.Cells[col];
        int cw = Theme.Measure("MMMMMMMMMM", Theme.Data).Width / 10;
        int x = r.X, y = r.Y + (r.Height - Theme.Data.Height) / 2;
        bool first = true;
        int col0 = 0;
        foreach (Match m in AsmTok.Matches(text))
        {
            if (x + col0 * cw > r.Right) break;
            Color c = Theme.Ink;
            if (m.Groups["sp"].Success) { col0 += m.Length; continue; }
            if (m.Groups["num"].Success) c = Theme.Num;
            else if (m.Groups["id"].Success)
            {
                if (first) c = Theme.Acc2;
                else if (AsmReg.IsMatch(m.Value)) c = Theme.Acc;
                else if (m.Value is "PTR" or "QWORD" or "DWORD" or "WORD" or "BYTE" or "XMMWORD" or "ptr" or "qword" or "dword" or "word" or "byte") c = Theme.Mut;
                first = false;
            }
            else if (m.Value is "[" or "]") c = Theme.Mut;
            TextRenderer.DrawText(g, m.Value, first || c != Theme.Acc2 ? Theme.Data : Theme.Data, new Point(x + col0 * cw, y), c, Theme.TextFlags);
            col0 += m.Length;
        }
        return true;
    }

    // ───────────────────────── extras ─────────────────────────
    private async Task ReadMemory()
    {
        if (_backend == null || string.IsNullOrWhiteSpace(_memAddr.Text)) return;
        string q = _memAddr.Text.Trim();
        var lines = new List<string>();
        JsonObject? res;
        bool isAddr = q.StartsWith("0x", StringComparison.OrdinalIgnoreCase) || q.StartsWith('$') || q.StartsWith('*');
        if (!isAddr && !q.Contains('@') && !IsComProject)
        {
            // C10b: com tipo do C (variavel, campo, elemento, ponteiro), no frame escolhido na aba Variaveis
            try
            {
                res = await _backend.Call("variable", new { expr = q, frame = _vars.Frame }) as JsonObject;
                lines.AddRange(VariablesPanel.TypedMemoryLines(res!));
                if (res!["block"] is JsonObject block)
                {
                    lines.Add("");
                    lines.AddRange(HexDump(ToLong(block["addr"]), block["hex"]!.GetValue<string>()));
                }
                _memory.Text = string.Join(Environment.NewLine, lines);
                return;
            }
            catch (BackendException) { lines.Clear(); }
        }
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

    private async Task WatchSymbol(string kind)
    {
        if (_backend == null || string.IsNullOrWhiteSpace(_memAddr.Text)) return;
        string q = _memAddr.Text.Trim();
        string? field = null;
        int dot = q.IndexOf(':');
        if (dot > 0) { field = q[(dot + 1)..]; q = q[..dot]; }
        var res = await _backend.Call("watch", new { symbol = q, field, kind }) as JsonObject;
        Log($"watchpoint {res?["number"]}: {res?["expr"]}");
        if (IsComProject) await RefreshDosDebug();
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
        if (_backend == null || !await RequireLicense()) return;
        _busy = true;
        SetRun(RunState.Running);
        UpdateButtons();
        SetState("verificando alinhamento em runtime…");
        try
        {
            var res = await _backend.Call("align_check") as JsonObject;
            var rows = new List<GridRow>();
            foreach (var v in res?["violations"]?.AsArray() ?? [])
            {
                string kind = v!["kind"]!.GetValue<string>() == "entry" ? "entrada" : "call";
                string dest = v["target"]?.GetValue<string>() ?? "";
                string chain = string.Join(" ← ", v["chain"]!.AsArray().Select(c => c!.GetValue<string>()));
                rows.Add(new GridRow(kind, $"{v["file"]}:{v["line"]}", v["func"]!.GetValue<string>(), v["rsp_mod16"]!.ToString(),
                    (dest.Length > 0 ? dest + "   " : "") + chain)
                { Tag = (v["path"]!.GetValue<string>(), v["line"]!.GetValue<int>()), CellFore = [null, null, Theme.Mut, Theme.Err, null] });
            }
            _align.SetRows(rows);
            _tabAlign.Badge = rows.Count > 0 ? rows.Count.ToString(CultureInfo.InvariantCulture) : null;
            _tabAlign.BadgeColor = Theme.Err;
            _bottomTabs.Refresh(_tabAlign);
            Log(res?["report"]?.GetValue<string>() ?? "");
            _bottomTabs.Select(_tabAlign);
            _toast.Show(rows.Count == 0 ? "ALINHAMENTO · NENHUMA VIOLAÇÃO" : $"ALINHAMENTO · {rows.Count} VIOLAÇ{(rows.Count == 1 ? "ÃO" : "ÕES")}", 2200);
            HandleStop(res);
        }
        finally
        {
            _busy = false;
            if (_run == RunState.Running) SetRun(_stopped ? RunState.Stopped : RunState.None);
            UpdateButtons();
        }
    }

    private async Task AttachDialog()
    {
        if (_backend == null || !await RequireLicense()) return;
        string? pid = Prompt("Anexar a processo", "PID do processo:");
        if (pid == null || !int.TryParse(pid, out int n)) return;
        var res = await _backend.Call("attach", new { pid = n }) as JsonObject;
        HandleStop(res);
        UpdateButtons();
    }

    private string? Prompt(string title, string label, string value = "", int width = 360)
    {
        using var f = new Form
        {
            Text = title, Width = Theme.S(width), Height = Theme.S(160), FormBorderStyle = FormBorderStyle.FixedDialog, StartPosition = FormStartPosition.CenterParent,
            MinimizeBox = false, MaximizeBox = false, BackColor = Theme.Panel, ForeColor = Theme.Ink, Font = Theme.Ui,
        };
        f.HandleCreated += (_, _) => Theme.TitleBar(f);
        var tb = new TextBox { Text = value };
        var field = new Field(tb, Theme.S(width - 44)) { Left = Theme.S(14), Top = Theme.S(36) };
        var ok = new NeonButton("", "OK") { Top = Theme.S(74) };
        var cancel = new NeonButton("", "Cancelar") { Top = Theme.S(74) };
        cancel.Left = field.Right - cancel.Width;
        ok.Left = cancel.Left - ok.Width - Theme.S(8);
        ok.Click += (_, _) => { f.DialogResult = DialogResult.OK; f.Close(); };
        cancel.Click += (_, _) => { f.DialogResult = DialogResult.Cancel; f.Close(); };
        tb.KeyDown += (_, e) =>
        {
            if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; f.DialogResult = DialogResult.OK; f.Close(); }
            else if (e.KeyCode == Keys.Escape) { e.SuppressKeyPress = true; f.DialogResult = DialogResult.Cancel; f.Close(); }
        };
        f.Controls.AddRange([new Label { Text = label, Left = Theme.S(14), Top = Theme.S(12), AutoSize = true, ForeColor = Theme.Mut }, field, ok, cancel]);
        f.Shown += (_, _) => { tb.Focus(); tb.SelectAll(); };
        return f.ShowDialog(this) == DialogResult.OK ? tb.Text : null;
    }

    protected override async void OnKeyDown(KeyEventArgs e)
    {
        if (_boot != null)
        {
            e.Handled = e.SuppressKeyPress = true;
            _boot.Close();
            return;
        }
        base.OnKeyDown(e);
        // com o terminal em uso, quase tudo e do shell (Ctrl+S, Ctrl+F, F1, Esc...)
        if (_terminals.Current is { ContainsFocus: true } && !TerminalView.IsAppKey(e.KeyData)) return;
        // edicao/busca: valem tambem com o programa rodando
        bool editKey = true;
        if (e.Alt && e.Shift && !e.Control && e.KeyCode == Keys.Enter) SetFocusMode(!_shell.FocusMode);
        else if (e.Control && e.Shift && e.KeyCode == Keys.F) OpenProjectSearch();
        else if (e.Control && !e.Alt && e.KeyCode == Keys.Oemtilde) { if (e.Shift) OpenNewTerminal(); else ToggleTerminal(); }
        else if (e.Control && !e.Shift && e.KeyCode == Keys.F && CurrentView != null) _findBar.Open(replace: false);
        else if (e.Control && e.KeyCode == Keys.H && CurrentView != null) _findBar.Open(replace: true);
        else if (e.KeyCode == Keys.F3 && CurrentView != null)
        {
            if (_findBar.Visible && _findBar.Query.Length > 0) _findBar.Next(e.Shift);
            else _findBar.Open(replace: false);
        }
        else if (e.Control && e.KeyCode == Keys.G) GoToLineDialog();
        else if (e.KeyCode == Keys.OemPeriod && e.Control && !e.Shift && !e.Alt && EditorMode && CurrentView != null) _ = Guard(ShowQuickFixes);
        else if (e.KeyCode == Keys.F1 && !e.Control && !e.Alt) _ = Guard(() => OpenDocs(CurrentView?.WordAtCaret()));
        else if (e.KeyCode == Keys.F12 && e.Shift && CurrentView != null) _ = Guard(FindReferences);
        else if (e.KeyCode == Keys.F12 && !e.Shift && CurrentView != null) _ = Guard(GoToDefinition);
        else if (e.Alt && e.KeyCode == Keys.Left) _ = Guard(() => NavigateHistory(-1));
        else if (e.Alt && e.KeyCode == Keys.Right) _ = Guard(() => NavigateHistory(+1));
        else if (e.KeyCode == Keys.Escape && _findBar.Visible) _findBar.CloseBar();
        else editKey = false;
        if (editKey)
        {
            e.Handled = e.SuppressKeyPress = true;
            return;
        }
        Func<Task>? act = e.KeyCode switch
        {
            Keys.F5 when EditorMode && e.Control && !e.Shift && !e.Alt => OpenBrowser,
            >= Keys.F5 and <= Keys.F11 when EditorMode => null,
            Keys.S when e.Control => SaveCurrentFile,
            Keys.F5 when e.Control && e.Shift => () => Back("cont"),
            Keys.F10 when e.Shift => () => Back("line"),
            Keys.F7 when e.Shift => () => Back("stepi"),
            Keys.F5 when e.Control => RunNoDebug,
            Keys.F5 when e.Shift => () => Exec("kill"),
            Keys.F5 => () => _stopped ? Exec("cont") : RunWithBuild(),
            Keys.F10 => () => Exec("next"),
            Keys.F11 when e.Shift => () => Exec("finish"),
            Keys.F11 => () => Exec("step"),
            Keys.F7 => () => Exec("stepi"),
            Keys.F8 => () => Exec("nexti"),
            Keys.F6 when !e.Control && !e.Shift && !e.Alt => RecordFlow,
            Keys.O when e.Control && e.Shift => OpenEditorDialog,
            Keys.O when e.Control => OpenProjectDialog,
            Keys.N when e.Control => NewProject,
            _ => null,
        };
        // Shift+F5 (parar) e F6 (parar a gravacao) tem de funcionar justamente com o programa rodando
        if (act != null && (!_busy || e.KeyCode == Keys.F5 && e.Shift || e.KeyCode == Keys.F6))
        {
            e.Handled = true;
            await Guard(act);
        }
    }

    /// <summary>Aba Docs no lugar dos editores; com palavra (F1), abre a pagina dela.</summary>
    private async Task OpenDocs(string? word)
    {
        string? library = null;
        // asm: NASM + bibliotecas chamadas por extern (SDL, Win32); C/H: referencia C + SDL + Win32
        if (CurrentView is { IsAsm: false } other && other.Language != Language.C) word = null; // a documentacao e de asm e C
        if (CurrentView is CodeView view && word != null) library = IsComProject ? (view.IsAsm ? "nasm,dos*" : null) : view.IsAsm ? "nasm,sdl3*,win32" : "c,sdl3*,win32";
        _docsPage ??= _editorTabs.Add("Docs", _docs);
        _editorTabs.Select(_docsPage);
        UpdateCodeHeader();
        if (_backend == null) return;
        if (!string.IsNullOrWhiteSpace(word)) await _docs.Lookup(word, library);
        else if (_docs.CurrentId.Length == 0 && await _docs.EnsureInstalled()) await _docs.Navigate(DocsPanel.HomePage);
        if (string.IsNullOrWhiteSpace(word)) _docs.FocusSearch();
    }

    /// <summary>Roda 'asmdbg docs build' (baixa com SHA256 fixo e indexa) e recarrega a aba Docs.</summary>
    private async Task InstallDocs()
    {
        if (_backend == null) return;
        SetFocusMode(false); // o andamento sai na aba Saida
        SetState("docs: baixando e indexando…");
        _bottomTabs.Select(_tabOutput);
        Log("[docs] asmdbg docs build");
        using var proc = Process.Start(_backend.DocsBuildCommand()) ?? throw new InvalidOperationException("nao consegui iniciar o docs build");
        proc.OutputDataReceived += (_, ev) => { if (ev.Data != null) BeginInvoke(() => Log("[docs] " + ev.Data)); };
        proc.ErrorDataReceived += (_, ev) => { if (!string.IsNullOrEmpty(ev.Data)) BeginInvoke(() => Log("[docs] " + ev.Data)); };
        proc.BeginOutputReadLine();
        proc.BeginErrorReadLine();
        await proc.WaitForExitAsync();
        if (proc.ExitCode != 0) { SetState("docs: falhou (veja a aba Saída)"); return; }
        SetState("docs: instalada");
        await _docs.Reload();
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        bool leave;
        try { leave = ConfirmUnsaved(_editors.ToList(), "Fechar o asmdbg"); }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            MessageBox.Show(this, ex.Message, "Fechar o asmdbg", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            leave = false;
        }
        if (!leave || (_installUpdate && !StartInstaller())) { e.Cancel = true; return; }
        _updateTimer.Dispose();
        _servers?.DisposeAndWait();
        _backend?.Dispose();
        foreach (var view in _terminals.Views.ToList()) _terminals.Close(view);
        base.OnFormClosing(e);
    }
}

/// <summary>Campo de texto com borda arredondada --line (hospeda um TextBox sem borda).</summary>
internal sealed class Field : Panel
{
    private readonly TextBox _box;

    public Field(TextBox box, int width)
    {
        _box = box;
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel;
        box.Font = Theme.Value;
        Theme.NativeBox(box);
        box.BackColor = Theme.Panel2;
        Height = Theme.S(28);
        if (width > 0) Width = width;
        Margin = new Padding(Theme.S(3));
        Padding = new Padding(Theme.S(8), (Height - box.PreferredHeight) / 2, Theme.S(8), 0);
        box.Dock = DockStyle.Fill;
        Controls.Add(box);
        box.GotFocus += (_, _) => Invalidate();
        box.LostFocus += (_, _) => Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Parent?.BackColor ?? Theme.Panel);
        g.SmoothingMode = System.Drawing.Drawing2D.SmoothingMode.AntiAlias;
        var r = new RectangleF(0.5f, 0.5f, Width - 1, Height - 1);
        Theme.FillRound(g, Theme.Panel2, r, Theme.S(5));
        Theme.DrawRound(g, _box.Focused ? Theme.Acc2 : Theme.Line, r, Theme.S(5));
    }
}
