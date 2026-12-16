using System.ComponentModel;
using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Opcoes do novo projeto (P2), na forma que o servidor (new_project) recebe.</summary>
public sealed record NewProjectOptions(string Name, string Location, string[] Platforms, string MainLang, bool Wrapper,
    bool Sample, bool Git, bool Toml, string Kind = "cli", bool PlatformInc = false)
{
    public string Root => Path.Combine(Location, Name);
}

/// <summary>Assistente "Novo projeto": nome, pasta, plataformas e as caixas de opcao. Pintado com os
/// controles do Theme; quem cria e o servidor (callback), o erro volta para a janela.</summary>
public sealed class NewProjectDialog : Form
{
    private static readonly Regex NameRe = new(@"^[A-Za-z_][A-Za-z0-9_-]{0,63}$");

    private readonly TextBox _name = new(), _dir = new();
    private readonly NeonButton _browse = new("…", ""), _win = new("", "Windows"), _linux = new("", "Linux"),
        _mainAsm = new("", "main em asm"), _mainC = new("", "main em C"), _onlyC = new("", "só C"), _onlyCInfo = new("ⓘ", ""), _wrapper = new("", "Wrapper C SysV"),
        _wrapperInfo = new("ⓘ", ""), _platform = new("", "platform.inc"), _platformInfo = new("ⓘ", ""),
        _cli = new("", "CLI (console)"), _gui = new("", "GUI (SDL3)"), _com = new("", "DOS .COM"), _exe = new("", "DOS .EXE"), _comInfo = new("ⓘ", ""),
        _sample = new("", "Exemplo"), _git = new("", "git init"), _toml = new("", "asmdbg.toml"),
        _create = new("✚", "Criar"), _cancel = new("", "Cancelar");
    private readonly Label _preview = new() { AutoSize = false }, _error = new() { AutoSize = false };
    private readonly Func<NewProjectOptions, Task<string?>> _createFn;
    private readonly List<(Label Label, Control Ctl)> _rows = [];

    /// <summary>Texto do botao de info ao lado do wrapper.</summary>
    public const string WrapperInfo =
        "O que é o wrapper C SysV\n\n" +
        "Windows e Linux chamam funções de jeitos diferentes: no Windows (Win64) os argumentos vão em RCX, RDX, R8, R9 " +
        "e quem chama reserva 32 bytes de shadow space; no Linux (SysV) vão em RDI, RSI, RDX, RCX, R8, R9, sem shadow space, " +
        "e os registradores preservados também mudam.\n\n" +
        "Com o wrapper, todo o asm do projeto é escrito em SysV nos dois sistemas. No Windows, as chamadas a funções de C " +
        "passam por funções *_sysv em wrapper/wrapper_sysv.c, que recebem os argumentos em SysV e chamam a função real em Win64; " +
        "esse arquivo só é compilado no Windows. No Linux o asm chama as funções direto.\n\n" +
        "Sem o wrapper, o asm usa a convenção de cada plataforma. Só vale com Windows marcado.";

    /// <summary>Texto do botao de info ao lado do tipo DOS .COM.</summary>
    public const string ComInfo =
        "O que é o projeto DOS .COM\n\n" +
        "Um programa de 16 bits para MS-DOS no formato .COM: a imagem crua que o DOS carrega no endereço CS:0100h, " +
        "por isso o fonte começa com bits 16 e org 100h. Tudo fica num segmento de 64 KB e as chamadas ao sistema " +
        "são interrupções (INT 21h, com o número da função em AH).\n\n" +
        "nasm -f bin gera build/<nome>.com, sem CMake, C nem linker. Executar compila e depura o .COM no emulador 8086 " +
        "nativo do asmdbg (8086/80186 e 386 em modo real, com cpu 386 no fonte): breakpoints, passos, registradores de 16 " +
        "bits (e de 32 quando o programa usa o 386), pilha SS:SP e a janela Tela DOS, " +
        "que mostra a tela do programa e recebe o teclado dele. Instruções de 486+, ponto flutuante e funções do DOS que o " +
        "emulador não tem param explicando o que faltou. " +
        "A análise roda as regras próprias de DOS (string sem $ no INT 21h/09h, AH não carregado, push/pop desequilibrado, " +
        "programa sem saída para o DOS, segmento errado, código caindo nos dados) e as que não dependem de arquitetura; " +
        "as de pilha, ABI e fluxo do x86-64 ficam de fora.\n\n" +
        "Plataformas, main, wrapper e platform.inc não se aplicam; o asmdbg.toml vem sempre, porque é ele que marca o projeto " +
        "(target = \"com\"). Com Exemplo, main.asm imprime uma linha pelo INT 21h; sem, vem vazio. A documentação do MS-DOS e " +
        "das interrupções fica na aba Docs.\n\n" +
        "DOS .EXE: o mesmo, com segmentos separados de código, dados e pilha (cada um com até 64 KB) e vários .asm. " +
        "Cada fonte vira um objeto (nasm -f obj) e o linker do asmdbg gera build/<nome>.exe (MZ) com um .map ao lado. " +
        "O programa começa no label ..start com DS apontando para o PSP: carregue o segmento dos dados (mov ax, data / " +
        "mov ds, ax) antes de usar as variáveis. target = \"exe\" no asmdbg.toml.";

    /// <summary>Texto do botao de info ao lado do platform.inc.</summary>
    public const string PlatformInfo =
        "O que é o platform.inc\n\n" +
        "Um arquivo includes/platform.inc com o que muda entre Windows e Linux, para o mesmo .asm montar nos dois: " +
        "bits 64 e default rel; EXTCALL(f), que no Linux chama funções de biblioteca pela PLT (wrt ..plt, exigido em PIE); " +
        "a seção .note.GNU-stack no Linux; e, conforme o wrapper, as macros ARG1..ARG4 e SHADOW (registradores dos " +
        "argumentos e shadow space de cada plataforma) ou a ponte que o main em asm usa para entrar em SysV no Windows.\n\n" +
        "É opcional: sem ele, isso fica por sua conta no seu código. O exemplo usa essas macros, então com Exemplo " +
        "marcado ele vem junto.";

    /// <summary>Texto do botao de info ao lado de "só C".</summary>
    public const string OnlyCInfo =
        "O que é o projeto só em C\n\n" +
        "Um projeto CMake só com C, sem NASM: src/main.c e o CMakeLists.txt (LANGUAGES C), para Windows, Linux ou os dois. " +
        "Com Exemplo, o CLI imprime uma linha com puts e o GUI abre uma janela em branco com o laço de eventos do SDL3; " +
        "sem, main.c vem vazio.\n\n" +
        "Compila, executa e depura como os outros: breakpoints no .c, passos, registradores, pilha e avaliar expressões. " +
        "A análise estática não se aplica, porque as regras do asmdbg leem o assembly; a aba Achados fica vazia. " +
        "Wrapper e platform.inc são do asm e não se aplicam.";

    private bool _platformChosen;
    private bool? _tomlBeforeCom;

    public NewProjectDialog(Func<NewProjectOptions, Task<string?>> create, string location)
    {
        _createFn = create;
        Text = "Novo projeto";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(640), Theme.S(470));
        _name.Text = "meu_projeto";
        _dir.Text = location;
        foreach (var b in new[] { _cli, _win, _linux, _mainAsm, _sample, _toml }) b.Active = true;
        var nameField = new Field(_name, Theme.S(300)) { BackColor = Theme.Panel };
        var dirField = new Field(_dir, Theme.S(440)) { BackColor = Theme.Panel };
        _browse.Width = Theme.S(34);
        Row("Nome", nameField);
        Row("Pasta", Flow(dirField, _browse));
        Row("Tipo", Flow(_cli, _gui, _com, _exe, _comInfo));
        Row("Plataformas", Flow(_win, _linux));
        Row("Código", Flow(_mainAsm, _mainC, _onlyC, _onlyCInfo));
        _wrapperInfo.Width = _platformInfo.Width = _comInfo.Width = _onlyCInfo.Width = Theme.S(28);
        Row("Opções", Flow(_wrapper, _wrapperInfo, _platform, _platformInfo, _sample));
        Row("", Flow(_git, _toml));
        _preview.Font = Theme.UiSmall;
        _preview.ForeColor = Theme.Mut;
        _error.Font = Theme.UiSmall;
        _error.ForeColor = Theme.Err;
        Controls.AddRange([_preview, _error, _create, _cancel]);
        _win.Click += (_, _) => Toggle(_win);
        _linux.Click += (_, _) => Toggle(_linux);
        foreach (var kind in new[] { _cli, _gui, _com, _exe })
            kind.Click += (_, _) => { _cli.Active = kind == _cli; _gui.Active = kind == _gui; _com.Active = kind == _com; _exe.Active = kind == _exe; Changed(); };
        foreach (var lang in new[] { _mainAsm, _mainC, _onlyC })
            lang.Click += (_, _) => { _mainAsm.Active = lang == _mainAsm; _mainC.Active = lang == _mainC; _onlyC.Active = lang == _onlyC; Changed(); };
        foreach (var b in new[] { _wrapper, _sample, _git, _toml }) b.Click += (_, _) => Toggle(b);
        _platform.Click += (_, _) => { _platformChosen = !_platformChosen; Changed(); };
        _browse.Click += (_, _) =>
        {
            using var dlg = new FolderBrowserDialog { Description = "Pasta onde o projeto será criado", UseDescriptionForTitle = true, SelectedPath = _dir.Text };
            if (dlg.ShowDialog(this) == DialogResult.OK) _dir.Text = dlg.SelectedPath;
        };
        _name.TextChanged += (_, _) => Changed();
        foreach (var box in new[] { _name, _dir })
            box.KeyDown += async (_, e) =>
            {
                if (e.KeyCode == Keys.Enter && _create.Enabled) { e.SuppressKeyPress = true; await Submit(); }
                else if (e.KeyCode == Keys.Escape) { DialogResult = DialogResult.Cancel; Close(); }
            };
        _dir.TextChanged += (_, _) => Changed();
        _create.Click += async (_, _) => await Submit();
        _cancel.Click += (_, _) => { DialogResult = DialogResult.Cancel; Close(); };
        var tip = Theme.MakeToolTip();
        tip.SetToolTip(_wrapper, WrapperInfo);
        tip.SetToolTip(_wrapperInfo, WrapperInfo);
        tip.SetToolTip(_platform, PlatformInfo);
        tip.SetToolTip(_platformInfo, PlatformInfo);
        _infoTip = tip;
        _wrapperInfo.Click += (_, _) => ToggleInfo(_wrapperInfo, WrapperInfo);
        _platformInfo.Click += (_, _) => ToggleInfo(_platformInfo, PlatformInfo);
        tip.SetToolTip(_com, ComInfo);
        tip.SetToolTip(_exe, ComInfo);
        tip.SetToolTip(_comInfo, ComInfo);
        _comInfo.Click += (_, _) => ToggleInfo(_comInfo, ComInfo);
        tip.SetToolTip(_onlyC, OnlyCInfo);
        tip.SetToolTip(_onlyCInfo, OnlyCInfo);
        _onlyCInfo.Click += (_, _) => ToggleInfo(_onlyCInfo, OnlyCInfo);
        Deactivate += (_, _) => HideInfo();
        Move += (_, _) => HideInfo();
        FormClosed += (_, _) => HideInfo();
        tip.SetToolTip(_sample, "Com exemplo: CLI imprime uma linha com puts; GUI abre uma janela em branco com o laço de eventos do SDL3 (traz o platform.inc). Sem: projeto em branco, só a configuração de build e os fontes vazios já ligados no CMake, sem nenhum código.");
        tip.SetToolTip(_gui, "SDL3 obtido pelo CMake: no Windows o pacote oficial para MinGW (SHA256 fixo, DLL copiada para o lado do exe); no Linux o do sistema ou, sem ele, o fonte oficial");
        tip.SetToolTip(_toml, "Grava o asmdbg.toml com a ABI do projeto (sem ele o asmdbg detecta sozinho)");
        HandleCreated += (_, _) => Theme.DarkTitleBar(this);
        Changed();
    }

    /// <summary>Resultado depois de Criar (null se cancelou).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public NewProjectOptions? Result { get; private set; }

    public TextBox NameBox => _name;
    public TextBox DirBox => _dir;
    public NeonButton WindowsButton => _win;
    public NeonButton LinuxButton => _linux;
    public NeonButton MainCButton => _mainC;
    public NeonButton OnlyCButton => _onlyC;
    public NeonButton OnlyCInfoButton => _onlyCInfo;
    public NeonButton WrapperButton => _wrapper;
    public NeonButton WrapperInfoButton => _wrapperInfo;
    public NeonButton PlatformIncButton => _platform;
    public NeonButton PlatformInfoButton => _platformInfo;

    private ToolTip? _infoTip;
    private ClickOutside? _infoCloser;
    private NeonButton? _infoBtn;

    /// <summary>Info aberta pelo clique num ⓘ (fecha ao clicar fora, Esc, de novo no ⓘ ou ao sair da janela).</summary>
    public bool InfoOpen => _infoCloser != null;
    public NeonButton? OpenInfoButton => _infoBtn;

    private void ToggleInfo(NeonButton btn, string text)
    {
        bool same = _infoBtn == btn;
        HideInfo();
        if (!same) ShowInfo(btn, text);
    }

    private void ShowInfo(NeonButton btn, string text)
    {
        if (_infoTip == null) return;
        _infoTip.Show(text, btn, 0, btn.Height + Theme.S(4));
        _infoBtn = btn;
        _infoCloser = new ClickOutside(this);
        Application.AddMessageFilter(_infoCloser);
    }

    public void HideInfo()
    {
        if (_infoCloser == null) return;
        Application.RemoveMessageFilter(_infoCloser);
        _infoCloser = null;
        if (_infoBtn != null) _infoTip?.Hide(_infoBtn);
        _infoBtn = null;
    }

    /// <summary>Fecha a info em qualquer clique fora do ⓘ (o clique no ⓘ fica com o Click, que alterna) ou Esc.</summary>
    private sealed class ClickOutside(NewProjectDialog dlg) : IMessageFilter
    {
        public bool PreFilterMessage(ref Message m)
        {
            const int WM_KEYDOWN = 0x100, WM_LBUTTONDOWN = 0x201, WM_RBUTTONDOWN = 0x204, WM_MBUTTONDOWN = 0x207,
                WM_NCLBUTTONDOWN = 0xA1, WM_NCRBUTTONDOWN = 0xA4;
            bool click = m.Msg is WM_LBUTTONDOWN or WM_RBUTTONDOWN or WM_MBUTTONDOWN or WM_NCLBUTTONDOWN or WM_NCRBUTTONDOWN;
            if (click && !(m.Msg == WM_LBUTTONDOWN && dlg._infoBtn != null && m.HWnd == dlg._infoBtn.Handle)) dlg.BeginInvoke(dlg.HideInfo);
            else if (m.Msg == WM_KEYDOWN && (Keys)(int)m.WParam == Keys.Escape) { dlg.BeginInvoke(dlg.HideInfo); return true; }
            return false;
        }
    }
    public NeonButton SampleButton => _sample;
    public NeonButton GuiButton => _gui;
    public NeonButton ComButton => _com;
    public NeonButton ExeButton => _exe;
    public NeonButton ComInfoButton => _comInfo;
    public NeonButton TomlButton => _toml;
    public NeonButton MainAsmButton => _mainAsm;
    public NeonButton CreateButton => _create;
    public string ErrorText => _error.Text;
    public string PreviewText => _preview.Text;

    private static FlowLayoutPanel Flow(params Control[] ctls)
    {
        var f = new FlowLayoutPanel { AutoSize = true, WrapContents = false, BackColor = Theme.Panel, Margin = Padding.Empty, Padding = Padding.Empty };
        f.Controls.AddRange(ctls);
        return f;
    }

    private void Row(string label, Control ctl)
    {
        var l = new Label { Text = label, AutoSize = false, Font = Theme.UiSmall, ForeColor = Theme.Mut, TextAlign = ContentAlignment.MiddleLeft };
        _rows.Add((l, ctl));
        Controls.Add(l);
        Controls.Add(ctl);
    }

    private void Toggle(NeonButton b)
    {
        b.Active = !b.Active;
        Changed();
    }

    public NewProjectOptions Current()
    {
        var plats = new List<string>();
        if (_win.Active) plats.Add("windows");
        if (_linux.Active) plats.Add("linux");
        if (_com.Active || _exe.Active)   // DOS: sem plataforma, main em C, wrapper nem platform.inc; asmdbg.toml sempre
            return new NewProjectOptions(_name.Text.Trim(), _dir.Text.Trim(), [], "asm", false, _sample.Active, _git.Active, true,
                _exe.Active ? "exe" : "com", false);
        bool onlyC = _onlyC.Active;      // so C: sem wrapper nem platform.inc (sao do asm)
        return new NewProjectOptions(_name.Text.Trim(), _dir.Text.Trim(), [.. plats], onlyC ? "only-c" : _mainC.Active ? "c" : "asm",
            _wrapper.Active && _win.Active && !onlyC, _sample.Active, _git.Active, _toml.Active, _gui.Active ? "gui" : "cli",
            (_platformChosen || _sample.Active) && !onlyC);
    }

    /// <summary>Erro de preenchimento (o que o servidor tambem recusaria), ou null.</summary>
    public static string? Validate(NewProjectOptions o)
    {
        if (!NameRe.IsMatch(o.Name)) return "Nome: letras, números, _ ou -, começando por letra ou _.";
        if (o.Location.Length == 0) return "Escolha a pasta.";
        if (o.Platforms.Length == 0 && o.Kind is not ("com" or "exe")) return "Escolha Windows, Linux ou os dois.";
        if (Directory.Exists(o.Root) && Directory.EnumerateFileSystemEntries(o.Root).Any()) return $"A pasta {o.Root} já existe e não está vazia.";
        return null;
    }

    private void Changed()
    {
        bool com = _com.Active || _exe.Active;
        if (com && _tomlBeforeCom == null) { _tomlBeforeCom = _toml.Active; _toml.Active = true; }   // obrigatorio no .COM
        else if (!com && _tomlBeforeCom is bool was) { _toml.Active = was; _tomlBeforeCom = null; }
        bool onlyC = _onlyC.Active && !com;
        foreach (var b in new[] { _win, _linux, _mainAsm, _mainC, _onlyC, _toml }) b.Enabled = !com;
        _wrapper.Enabled = _win.Active && !com && !onlyC;
        _platform.Enabled = !_sample.Active && !com && !onlyC;        // o exemplo usa as macros: vem junto
        _platform.Active = !com && !onlyC && (_platformChosen || _sample.Active);
        var o = Current();
        if (com)
        {
            _preview.Text = (_exe.Active
                                ? $"{o.Root}\nDOS .EXE (16 bits) · nasm -f obj + linker do asmdbg -> build/{o.Name}.exe · "
                                : $"{o.Root}\nDOS .COM (16 bits) · nasm -f bin -> build/{o.Name}.com · ") +
                            (o.Sample ? "com exemplo (INT 21h)" : "em branco (sem código)");
            _error.Text = Validate(o) ?? "";
            _create.Enabled = _error.Text.Length == 0;
            return;
        }
        string abi = onlyC ? "só C, sem NASM" : !o.Platforms.Contains("windows") ? "asm em SysV" : o.Wrapper ? "asm em SysV, wrappers C no Windows" : "asm na ABI da plataforma";
        _preview.Text = $"{o.Root}\n{(o.Kind == "gui" ? "GUI SDL3 · " : "")}{string.Join(" + ", o.Platforms.Select(p => p == "windows" ? (onlyC ? "Windows" : "Windows (win64)") : (onlyC ? "Linux" : "Linux (elf64, PIE)")))} · {abi} · {(o.Sample ? "com exemplo" : o.PlatformInc ? "em branco + platform.inc" : "em branco (sem código)")}";
        _error.Text = Validate(o) ?? "";
        _create.Enabled = _error.Text.Length == 0;
    }

    public async Task Submit()
    {
        var o = Current();
        string? err = Validate(o) ?? await _createFn(o);
        if (err != null) { _error.Text = err; return; }
        Result = o;
        DialogResult = DialogResult.OK;
        if (Modal) Close();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_rows == null) return;
        int x0 = Theme.S(20), lw = Theme.S(100), y = Theme.S(20);
        foreach (var (l, c) in _rows)
        {
            if (c is FlowLayoutPanel) c.Size = c.PreferredSize;   // Field mantem a propria largura
            int h = Math.Max(c.Height, Theme.S(30));
            l.Bounds = new Rectangle(x0, y, lw, h);
            c.Location = new Point(x0 + lw, y + (h - c.Height) / 2);
            y += h + Theme.S(10);
        }
        int w = ClientSize.Width - 2 * x0;
        _preview.Bounds = new Rectangle(x0, y + Theme.S(4), w, Theme.S(58));    // pasta + resumo (pode quebrar)
        _error.Bounds = new Rectangle(x0, y + Theme.S(64), w, Theme.S(36));
        int by = ClientSize.Height - Theme.S(20) - _create.Height;
        _create.Location = new Point(ClientSize.Width - x0 - _create.Width, by);
        _cancel.Location = new Point(_create.Left - Theme.S(8) - _cancel.Width, by);
    }
}
