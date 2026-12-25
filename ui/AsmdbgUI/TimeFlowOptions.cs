using System.ComponentModel;
using System.Globalization;

namespace AsmdbgUI;

/// <summary>Opcoes do \"◉ Gravar\" de um projeto x86-64, lembradas por projeto: o marcador de frame (arquivo e linha;
/// nenhum = so tempo), a taxa de captura da janela (30, 60 ou 0 = sem tela) e o tamanho total do anel.</summary>
public sealed class TimeFlowRecordOptions
{
    public string? FrameFile { get; set; }
    public int FrameLine { get; set; }
    public bool NoFrame { get; set; }
    public int Screen { get; set; } = 30;
    public int RingMb { get; set; } = 256;

    public bool HasFrame => !NoFrame && FrameFile != null && FrameLine > 0;

    /// <summary>O argumento do marcador para `asmdbg timeflow build` (vazio sem marcador).</summary>
    [System.Text.Json.Serialization.JsonIgnore]
    public string FrameArgument => HasFrame ? $" --frame \"{FrameFile}:{FrameLine}\"" : "";
}

/// <summary>MB/s de cada fluxo da gravacao (blocos + diario, tela a 30/s e a 60/s) e se cada um foi medido na ultima
/// gravacao do projeto (flow_x64_rates) ou e o padrao.</summary>
public sealed record TimeFlowRates(double Ring, double Screen30, double Screen60, bool RingMeasured = false, bool Screen30Measured = false,
    bool Screen60Measured = false)
{
    /// <summary>Padrao sem medicao do projeto: blocos + diario de um jogo SDL sendo jogado (o maior medido) e as capturas
    /// comprimidas a 30 e a 60 por segundo (docs/timeflow/MEDICAO2.md). O mesmo do nucleo (server/timeflow_rates.c).</summary>
    public static readonly TimeFlowRates Default = new(1.9, 1.08, 2.16);

    public static TimeFlowRates FromJson(System.Text.Json.Nodes.JsonObject o)
    {
        (double, bool) Read(string key) => o[key] is System.Text.Json.Nodes.JsonObject s
            ? (s["mb_s"]?.GetValue<double>() ?? 0, s["measured"]?.GetValue<bool>() == true) : (0, false);
        var (r, rm) = Read("ring");
        var (s30, m30) = Read("screen_30");
        var (s60, m60) = Read("screen_60");
        return r > 0 && s30 > 0 && s60 > 0 ? new(r, s30, s60, rm, m30, m60) : Default;
    }
}

/// <summary>Um laco que a analise acha para marcador de frame (flow_x64_suggest, candidates): arquivo e linha do
/// rotulo, o nome e a funcao que mostra o frame chamada dentro dele (null = so chama outras funcoes).</summary>
public sealed record FrameLoop(string File, int Line, string Label, string? Shows)
{
    public static FrameLoop FromJson(System.Text.Json.Nodes.JsonObject o) =>
        new(o["file"]!.GetValue<string>(), o["line"]!.GetValue<int>(), o["label"]?.GetValue<string>() ?? "", o["shows"]?.GetValue<string>());

    /// <summary>Rotulo curto (".main_loop" em vez de "main.main_loop").</summary>
    public string ShortLabel => Label.Contains('.') ? Label[Label.IndexOf('.')..] : Label;

    /// <summary>Texto do item no menu dos lacos: "window.asm:278 .main_loop · chama SDL_RenderPresent".</summary>
    public string MenuText => $"{Path.GetFileName(File)}:{Line} {ShortLabel} · " + (Shows != null ? $"chama {Shows}" : "só chama outras funções");
}

/// <summary>Janela das opcoes do Gravar (mockup \"antes\", etapa 1).</summary>
public sealed class TimeFlowOptionsDialog : Form
{
    public static readonly int[] RingSizes = [128, 256, 512, 1024];
    public const string FrameInfo = "O TimeFlow conta frames pelas passagens por uma linha do programa (o marcador) e liga a elas as capturas da janela; "
        + "Pausar e revisar espera o programa nessa linha. O sugerido é um laço do código que volta ao início chamando uma função que mostra o frame "
        + "(ou o laço mais externo com chamadas). \"Nenhum\" = só tempo: sem tela e sem pausar no meio: a gravação abre ao Parar ou quando o programa termina.";
    public const string ScreenInfo = "Captura da janela de fora do processo, independente do fps do programa; cada captura fica ligada ao último frame pintado quando ela chegou. "
        + "A imagem pode ser de um frame vizinho (acima de 100 fps, até uns três). No Windows 10 pode aparecer uma borda em volta da janela durante a gravação. "
        + "Programa de console: sem janela, o TimeFlow mostra os dados (o diário de escritas em volta de cada ponto).";
    public const string RingInfo = "Gravação contínua desde o início: o mais antigo é descartado quando enche. O tamanho vale para tudo o que é guardado (blocos, escritas e capturas).";

    /// <summary>De onde veio o marcador escolhido (para destacar o botao e escrever a nota).</summary>
    private enum Source { None, Suggested, Loop, Cursor, Manual }

    private readonly TimeFlowRecordOptions _opt;
    private readonly TimeFlowRates _rates;
    private readonly List<FrameLoop> _loops;
    private readonly List<string> _files;
    private readonly (string File, int Line)? _cursor;
    private Source _source;
    private readonly NeonButton _useSuggested = new("⧗", "Sugerido"), _useLoop = new("☰", "Laços ▾"), _useManual = new("✎", "Arquivo e linha…"),
        _useCursor = new("↦", "Linha do cursor"), _none = new("∅", "Nenhum");
    private readonly NeonButton _s30 = new("", "30/s"), _s60 = new("", "60/s"), _s0 = new("", "sem tela");
    private readonly NeonButton[] _rings;
    private readonly NeonButton _ok = new("◉", "Gravar  F6"), _cancel = new("", "Cancelar");
    private readonly Label _frameText = new() { AutoSize = false }, _frameNote = new() { AutoSize = false }, _estimate = new() { AutoSize = false };
    private readonly Label _screenNote = new() { AutoSize = false, Text = ScreenInfo }, _ringNote = new() { AutoSize = false, Text = RingInfo };

    public TimeFlowOptionsDialog(TimeFlowRecordOptions current, IReadOnlyList<FrameLoop> loops, (string File, int Line)? cursor,
        TimeFlowRates? rates = null, IEnumerable<string>? files = null)
    {
        _rates = rates ?? TimeFlowRates.Default;
        _opt = new TimeFlowRecordOptions
        {
            FrameFile = current.FrameFile, FrameLine = current.FrameLine, NoFrame = current.NoFrame,
            Screen = current.Screen, RingMb = current.RingMb,
        };
        _loops = [.. loops];
        _files = (files ?? []).Where(IsMarkerFile).Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(p => p, StringComparer.OrdinalIgnoreCase).ToList();
        _cursor = cursor;
        if (!_opt.NoFrame && _opt.FrameFile == null && Suggested is { } s) { _opt.FrameFile = s.File; _opt.FrameLine = s.Line; }
        int found = LoopIndex(_opt.FrameFile, _opt.FrameLine);
        _source = !_opt.HasFrame ? Source.None : found == 0 ? Source.Suggested : found > 0 ? Source.Loop
            : cursor is { } c && Same(c.File, c.Line, _opt.FrameFile, _opt.FrameLine) ? Source.Cursor : Source.Manual;
        Text = "Gravar com o TimeFlow";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(720), Theme.S(490));
        _rings = RingSizes.Select(mb => new NeonButton("", mb >= 1024 ? $"{mb / 1024} GB" : $"{mb} MB")).ToArray();
        foreach (var l in new[] { _frameNote, _screenNote, _ringNote, _estimate }) { l.Font = Theme.UiSmall; l.ForeColor = Theme.Mut; }
        _frameText.Font = Theme.Data;
        _frameText.ForeColor = Theme.Ink;
        _estimate.ForeColor = Theme.Acc2;
        Controls.AddRange([_frameText, _frameNote, _useSuggested, _useLoop, _useManual, _useCursor, _none, _s30, _s60, _s0, _screenNote, _ringNote, _estimate, _ok, _cancel]);
        Controls.AddRange(_rings);
        _useSuggested.Enabled = _loops.Count > 0;
        _useLoop.Enabled = _loops.Count > 0;
        _useLoop.SetLabel("☰", $"Laços ({_loops.Count}) ▾");
        _useCursor.Enabled = cursor != null;
        _useManual.Enabled = _files.Count > 0;
        _useSuggested.Click += (_, _) => ChooseLoop(0);
        _useLoop.Click += (_, _) => ShowLoopMenu();
        _useManual.Click += (_, _) => AskFileLine();
        _useCursor.Click += (_, _) => { if (_cursor is { } c) Choose(c.File, c.Line, Source.Cursor); };
        _none.Click += (_, _) => { _opt.NoFrame = true; _source = Source.None; Refresh2(); };
        _s30.Click += (_, _) => { _opt.Screen = 30; Refresh2(); };
        _s60.Click += (_, _) => { _opt.Screen = 60; Refresh2(); };
        _s0.Click += (_, _) => { _opt.Screen = 0; Refresh2(); };
        for (int i = 0; i < _rings.Length; i++)
        {
            int mb = RingSizes[i];
            _rings[i].Click += (_, _) => { _opt.RingMb = mb; Refresh2(); };
        }
        _ok.Click += (_, _) => { DialogResult = DialogResult.OK; Close(); };
        _cancel.Click += (_, _) => { DialogResult = DialogResult.Cancel; Close(); };
        HandleCreated += (_, _) => Theme.TitleBar(this);
        Refresh2();
    }

    /// <summary>Compatibilidade: so o sugerido (sem a lista dos lacos).</summary>
    public TimeFlowOptionsDialog(TimeFlowRecordOptions current, (string File, int Line, string Label, string? Shows)? suggested, (string File, int Line)? cursor,
        TimeFlowRates? rates = null)
        : this(current, suggested is { } s ? [new FrameLoop(s.File, s.Line, s.Label, s.Shows)] : [], cursor, rates) { }

    private FrameLoop? Suggested => _loops.Count > 0 ? _loops[0] : null;

    private static bool IsMarkerFile(string path) =>
        path.EndsWith(".asm", StringComparison.OrdinalIgnoreCase) || path.EndsWith(".c", StringComparison.OrdinalIgnoreCase)
        || path.EndsWith(".inc", StringComparison.OrdinalIgnoreCase);

    private static bool Same(string? f1, int l1, string? f2, int l2) =>
        f1 != null && f2 != null && l1 == l2 && string.Equals(Path.GetFullPath(f1), Path.GetFullPath(f2), StringComparison.OrdinalIgnoreCase);

    private int LoopIndex(string? file, int line) => _loops.FindIndex(l => Same(l.File, l.Line, file, line));

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public TimeFlowRecordOptions Options => _opt;
    public string FrameText => _frameText.Text;
    public string FrameNote => _frameNote.Text;
    public string EstimateText => _estimate.Text;
    /// <summary>Os itens do menu \"Lacos\" (na ordem da analise: o sugerido primeiro).</summary>
    public IReadOnlyList<string> LoopTexts => _loops.Select(l => l.MenuText).ToList();
    /// <summary>Os arquivos que \"Arquivo e linha…\" oferece.</summary>
    public IReadOnlyList<string> Files => _files;
    /// <summary>Qual botao do marcador esta ativo (\"sugerido\", \"laco\", \"cursor\", \"manual\" ou \"nenhum\").</summary>
    public string ActiveSource => _source switch
    {
        Source.Suggested => "sugerido", Source.Loop => "laço", Source.Cursor => "cursor", Source.Manual => "manual", _ => "nenhum",
    };
    public void ChooseSuggested() => _useSuggested.PerformClick2();
    public void ChooseCursor() => _useCursor.PerformClick2();
    public void ChooseNone() => _none.PerformClick2();
    public void ChooseScreen(int rate) => (rate == 30 ? _s30 : rate == 60 ? _s60 : _s0).PerformClick2();
    public void ChooseRing(int mb) => _rings[Array.IndexOf(RingSizes, mb)].PerformClick2();

    /// <summary>O laco i da lista (0 = o sugerido).</summary>
    public void ChooseLoop(int index)
    {
        if (index < 0 || index >= _loops.Count) return;
        Choose(_loops[index].File, _loops[index].Line, index == 0 ? Source.Suggested : Source.Loop);
    }

    /// <summary>Arquivo e linha escolhidos a mao (o que a janela \"Arquivo e linha…\" faz ao confirmar). Devolve o erro, ou
    /// null se aceitou.</summary>
    public string? ChooseFileLine(string file, string lineText)
    {
        string? error = CheckFileLine(file, lineText, out int line);
        if (error != null) return error;
        int loop = LoopIndex(file, line);
        Choose(file, line, loop == 0 ? Source.Suggested : loop > 0 ? Source.Loop : Source.Manual);
        return null;
    }

    /// <summary>Confere arquivo e linha do marcador manual: o arquivo existe e a linha esta dentro dele. Se a linha nao tem
    /// instrucao, quem avisa e a compilacao da variante gravando (asmdbg timeflow build recusa).</summary>
    public static string? CheckFileLine(string? file, string lineText, out int line)
    {
        line = 0;
        if (string.IsNullOrWhiteSpace(file) || !File.Exists(file)) return "escolha um arquivo do projeto";
        if (!int.TryParse(lineText.Trim(), NumberStyles.Integer, CultureInfo.InvariantCulture, out line) || line < 1) return "linha inválida";
        int count = File.ReadLines(file).Count();
        if (line > count) return $"{Path.GetFileName(file)} tem {count} linhas";
        return null;
    }

    private void Choose(string file, int line, Source source)
    {
        _opt.FrameFile = file;
        _opt.FrameLine = line;
        _opt.NoFrame = false;
        _source = source;
        Refresh2();
    }

    private void ShowLoopMenu()
    {
        var menu = Theme.MakeMenu();
        for (int i = 0; i < _loops.Count; i++)
        {
            int index = i;
            var item = new ToolStripMenuItem((i == 0 ? "⧗ " : "") + _loops[i].MenuText + (i == 0 ? "  (sugerido)" : ""))
            {
                Checked = Same(_loops[i].File, _loops[i].Line, _opt.FrameFile, _opt.FrameLine) && _opt.HasFrame,
            };
            item.Click += (_, _) => ChooseLoop(index);
            menu.Items.Add(item);
        }
        menu.Show(_useLoop, new Point(0, _useLoop.Height));
    }

    private void AskFileLine()
    {
        string? root = _files.Count > 0 ? CommonFolder(_files) : null;
        string? start = _opt.HasFrame && _files.Any(f => string.Equals(f, _opt.FrameFile, StringComparison.OrdinalIgnoreCase)) ? _opt.FrameFile : _cursor?.File;
        using var dlg = new FrameLineDialog(_files, root, start, _opt.HasFrame && _source == Source.Manual ? _opt.FrameLine : _cursor?.Line ?? 1);
        if (dlg.ShowDialog(this) == DialogResult.OK && dlg.ChosenFile != null) ChooseFileLine(dlg.ChosenFile, dlg.Line.ToString(CultureInfo.InvariantCulture));
    }

    private static string? CommonFolder(List<string> files)
    {
        string? common = Path.GetDirectoryName(files[0]);
        foreach (var f in files)
            while (common != null && !f.StartsWith(common + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase)) common = Path.GetDirectoryName(common);
        return common;
    }

    /// <summary>"≈ X MB/s → o anel de N guarda os ultimos ~T" (todas as correntes somadas), com as taxas medidas na ultima
    /// gravacao do projeto ou, sem ela, as padrao (e o texto diz qual).</summary>
    public static string Estimate(int ringMb, int screen, TimeFlowRates? rates = null)
    {
        var r = rates ?? TimeFlowRates.Default;
        var pt = CultureInfo.GetCultureInfo("pt-BR");
        double rate = r.Ring + (screen == 30 ? r.Screen30 : screen == 60 ? r.Screen60 : 0);
        double secs = ringMb / rate;
        string held = secs >= 90 ? $"{(secs / 60).ToString("0.0", pt)} min" : $"{secs.ToString("0", pt)} s";
        string ring = ringMb >= 1024 ? $"{ringMb / 1024} GB" : $"{ringMb} MB";
        bool screenMeasured = screen == 0 || (screen == 30 ? r.Screen30Measured : r.Screen60Measured);
        string source = r.RingMeasured && screenMeasured ? "medido na última gravação deste projeto"
            : r.RingMeasured ? "blocos e escritas medidos na última gravação deste projeto; tela estimada de um jogo SDL"
            : "estimado de um jogo SDL a 144 fps; a primeira gravação deste projeto mede o dele";
        return $"≈ {rate.ToString("0.00", pt)} MB/s → o anel de {ring} guarda os últimos ~{held} ({source})";
    }

    private void Refresh2()
    {
        bool frame = _opt.HasFrame;
        if (!frame) _source = Source.None;
        if (frame)
        {
            int loop = LoopIndex(_opt.FrameFile, _opt.FrameLine);
            string label = loop >= 0 ? " " + _loops[loop].ShortLabel : "";
            string tag = _source switch
            {
                Source.Suggested => "  (sugerido)", Source.Loop => "  (laço da análise)", Source.Manual => "  (arquivo e linha)", _ => "",
            };
            _frameText.Text = $"{Path.GetFileName(_opt.FrameFile)}:{_opt.FrameLine}{label}{tag}";
            string shows = loop >= 0
                ? (_loops[loop].Shows != null ? $"Laço que chama {_loops[loop].Shows} e volta ao início (análise estática)."
                    : loop == 0 ? "Laço mais externo com chamadas (nenhum laço chama uma função que mostra o frame)."
                    : "Laço com chamadas que não chama uma função que mostra o frame (análise estática).")
                : "";
            _frameNote.Text = _source switch
            {
                Source.Suggested => shows + " Troque por outro laço, um arquivo e linha, a linha do cursor no editor, ou \"nenhum\" (só tempo).",
                Source.Loop => shows + " \"Sugerido\" volta à proposta da análise; \"nenhum\" = só tempo.",
                Source.Manual => (shows.Length > 0 ? shows + " " : "") + "Linha escolhida a mão: a compilação da variante gravando avisa se ela não tem instrução. \"Sugerido\" volta à proposta da análise.",
                _ => (shows.Length > 0 ? shows + " " : "") + "Linha escolhida no editor. \"Sugerido\" volta à proposta da análise; \"nenhum\" = só tempo.",
            };
        }
        else
        {
            _frameText.Text = "nenhum (só tempo)";
            _frameNote.Text = _loops.Count == 0 && !_opt.NoFrame
                ? "A análise não achou um laço com chamadas: escolha um arquivo e linha, a linha do cursor no editor, ou grave só no tempo."
                : "Sem marcador: sem tela e sem pausar no meio; a gravação abre ao Parar ou quando o programa termina.";
        }
        _useSuggested.Active = _source == Source.Suggested;
        _useLoop.Active = _source == Source.Loop;
        _useManual.Active = _source == Source.Manual;
        _useCursor.Active = _source == Source.Cursor;
        _none.Active = !frame;
        foreach (var b in new[] { _s30, _s60, _s0 }) b.Enabled = frame || b == _s0;
        int screen = frame ? _opt.Screen : 0;
        _s30.Active = screen == 30;
        _s60.Active = screen == 60;
        _s0.Active = screen == 0;
        for (int i = 0; i < _rings.Length; i++) _rings[i].Active = RingSizes[i] == _opt.RingMb;
        _estimate.Text = Estimate(_opt.RingMb, screen, _rates);
        PerformLayout();
    }

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_rings == null) return;
        int x0 = Theme.S(20), w = ClientSize.Width - 2 * x0, y = Theme.S(16) + Theme.S(26);
        _frameText.Bounds = new Rectangle(x0, y, w, Theme.S(22));
        y += Theme.S(26);
        int bx = x0;
        foreach (var b in new[] { _useSuggested, _useLoop, _useManual, _useCursor, _none }) { b.Location = new Point(bx, y); bx = b.Right + Theme.S(8); }
        y += _none.Height + Theme.S(6);
        _frameNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        y += Theme.S(44) + Theme.S(26);
        bx = x0;
        foreach (var b in new[] { _s30, _s60, _s0 }) { b.Location = new Point(bx, y); bx = b.Right + Theme.S(8); }
        y += _s0.Height + Theme.S(6);
        _screenNote.Bounds = new Rectangle(x0, y, w, Theme.S(52));
        y += Theme.S(58) + Theme.S(26);
        bx = x0;
        foreach (var b in _rings) { b.Location = new Point(bx, y); bx = b.Right + Theme.S(8); }
        y += _rings[0].Height + Theme.S(6);
        _ringNote.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        y += Theme.S(40);
        _estimate.Bounds = new Rectangle(x0, y, w, Theme.S(36));
        int by = ClientSize.Height - Theme.S(16) - _ok.Height;
        _ok.Location = new Point(ClientSize.Width - x0 - _ok.Width, by);
        _cancel.Location = new Point(_ok.Left - Theme.S(8) - _cancel.Width, by);
        Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        int x0 = Theme.S(20);
        void Head(string t, Control below) => Theme.Spaced(e.Graphics, t, Theme.TitleSmall, Theme.Acc2, x0, below.Top - Theme.S(24), 0.14);
        Head("MARCADOR DE FRAME", _frameText);
        Head("TELA", _s30);
        Head("ANEL", _rings[0]);
    }
}

/// <summary>\"Arquivo e linha…\" do marcador de frame: um arquivo do projeto (menu) e o numero da linha.</summary>
public sealed class FrameLineDialog : Form
{
    private readonly List<string> _files;
    private readonly string? _root;
    private readonly NeonButton _file = new("▾", "escolha o arquivo"), _ok = new("✓", "Usar esta linha");
    private readonly TextBox _line = new();
    private readonly Label _error = new() { AutoSize = false };

    public FrameLineDialog(List<string> files, string? root, string? file, int line)
    {
        _files = files;
        _root = root;
        Text = "Marcador de frame: arquivo e linha";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(520), Theme.S(170));
        var fileLab = new Label { Text = "Arquivo", AutoSize = false, Bounds = new Rectangle(Theme.S(16), Theme.S(14), Theme.S(90), Theme.S(22)), ForeColor = Theme.Mut };
        var lineLab = new Label { Text = "Linha", AutoSize = false, Bounds = new Rectangle(Theme.S(16), Theme.S(58), Theme.S(90), Theme.S(22)), ForeColor = Theme.Mut };
        _file.Location = new Point(Theme.S(110), Theme.S(10));
        _line.Bounds = new Rectangle(Theme.S(110), Theme.S(58), Theme.S(100), Theme.S(24));
        Theme.NativeBox(_line);
        _line.Text = Math.Max(1, line).ToString(CultureInfo.InvariantCulture);
        _error.Bounds = new Rectangle(Theme.S(16), Theme.S(92), Theme.S(488), Theme.S(22));
        _error.ForeColor = Theme.Warn;
        _error.Font = Theme.UiSmall;
        _ok.Location = new Point(ClientSize.Width - Theme.S(16) - _ok.Width, ClientSize.Height - Theme.S(14) - _ok.Height);
        Controls.AddRange([fileLab, lineLab, _file, _line, _error, _ok]);
        ChosenFile = file != null && files.Any(f => string.Equals(f, file, StringComparison.OrdinalIgnoreCase)) ? file : null;
        ShowFile();
        _file.Click += (_, _) =>
        {
            var menu = Theme.MakeMenu();
            foreach (var f in _files)
            {
                string path = f;
                var item = new ToolStripMenuItem(RelativeName(path)) { Checked = string.Equals(path, ChosenFile, StringComparison.OrdinalIgnoreCase) };
                item.Click += (_, _) => { ChosenFile = path; ShowFile(); };
                menu.Items.Add(item);
            }
            menu.Show(_file, new Point(0, _file.Height));
        };
        _ok.Click += (_, _) => Accept();
        _line.KeyDown += (_, e) => { if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; Accept(); } };
        HandleCreated += (_, _) => Theme.TitleBar(this);
    }

    public string? ChosenFile { get; private set; }
    public int Line { get; private set; }

    private string RelativeName(string path) => _root != null ? Path.GetRelativePath(_root, path).Replace('\\', '/') : path;

    private void ShowFile()
    {
        _file.SetLabel("▾", ChosenFile != null ? RelativeName(ChosenFile) : "escolha o arquivo");
        PerformLayout();
    }

    private void Accept()
    {
        string? error = TimeFlowOptionsDialog.CheckFileLine(ChosenFile, _line.Text, out int line);
        if (error != null) { _error.Text = error; return; }
        Line = line;
        DialogResult = DialogResult.OK;
        Close();
    }
}

internal static class NeonButtonClick
{
    /// <summary>Dispara o Click de um NeonButton (para os testes e os atalhos da janela).</summary>
    public static void PerformClick2(this NeonButton b)
    {
        if (!b.Enabled) return;
        typeof(Control).GetMethod("OnClick", System.Reflection.BindingFlags.Instance | System.Reflection.BindingFlags.NonPublic)!.Invoke(b, [EventArgs.Empty]);
    }
}
