using System.Reflection;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Testes da edicao do CodeView: as teclas entram pelo OnKeyDown/OnKeyPress com os modificadores
/// no KeyData (como o WinForms entrega), sem janela nem area de transferencia.</summary>
internal static partial class Program
{
    private static int _failed, _passed;
    private static readonly MethodInfo KeyDown = typeof(Control).GetMethod("OnKeyDown", BindingFlags.NonPublic | BindingFlags.Instance)!;
    private static readonly MethodInfo KeyPress = typeof(Control).GetMethod("OnKeyPress", BindingFlags.NonPublic | BindingFlags.Instance)!;

    [STAThread]
    private static int Main(string[] args)
    {
        if (args is ["--fake-lsp", ..]) return FakeLanguageServer.Run(pull: args.Contains("--pull"), lint: args.Contains("--lint"));
        // preferencias num arquivo temporario: os testes nao mexem no ui-settings.json do usuario
        string testSettings = Path.Combine(Path.GetTempPath(), $"asmdbg-ui-test-{Environment.ProcessId}.json");
        Environment.SetEnvironmentVariable("ASMDBG_UI_SETTINGS", testSettings);
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) Theme.Init(g.DpiX);
        // argumento opcional: so os testes cujo nome contem o texto (ex.: "TimeFlow")
        string filter = args.Length > 0 ? args[0] : "";
        var tests = typeof(Program).GetMethods(BindingFlags.NonPublic | BindingFlags.Static)
            .Where(m => m.Name.StartsWith("Test", StringComparison.Ordinal) && m.Name.Contains(filter, StringComparison.Ordinal)).ToList();
        // sem isto, uma excecao num evento da janela abre a caixa do .NET e o teste fica parado nela
        Application.ThreadException += (_, e) => { _failed++; Console.WriteLine("FALHOU num evento: " + e.Exception); };
        InMessageLoop(() =>
        {
            foreach (var m in tests)
            {
                try { m.Invoke(null, null); _passed++; }
                catch (TargetInvocationException ex) { _failed++; Console.WriteLine($"FALHOU {m.Name}: {ex.InnerException?.Message}"); }
                // nenhum teste pode deixar as preferencias apontando para fora do arquivo temporario
                if (Environment.GetEnvironmentVariable("ASMDBG_UI_SETTINGS") != testSettings)
                {
                    _failed++;
                    Console.WriteLine($"FALHOU {m.Name}: deixou ASMDBG_UI_SETTINGS fora do arquivo temporario (os seguintes gravariam no do usuario)");
                    Environment.SetEnvironmentVariable("ASMDBG_UI_SETTINGS", testSettings);
                }
            }
        });
        Console.WriteLine($"{_passed} ok, {_failed} falharam");
        return _failed == 0 ? 0 : 1;
    }

    /// <summary>Roda `body` dentro de um Application.Run, como o AsmdbgUI.exe e o TimeFlow.exe. Fora de um laco de
    /// mensagens, cada Application.DoEvents (o Pump dos testes) fecha o seu proprio laco e o WinForms troca o
    /// WindowsFormsSynchronizationContext por um SynchronizationContext simples: as continuacoes dos awaits iam para o
    /// pool de threads, controles ganhavam handle em threads sem mensagens e o teste travava (SetWindowPos esperando
    /// esse thread) ou o relogio ao vivo nunca tocava.</summary>
    private static void InMessageLoop(Action body)
    {
        var loop = new ApplicationContext();
        System.Runtime.ExceptionServices.ExceptionDispatchInfo? failure = null;
        using var start = new System.Windows.Forms.Timer { Interval = 1 };
        start.Tick += (_, _) =>
        {
            start.Stop();
            try { body(); }
            catch (Exception ex) { failure = System.Runtime.ExceptionServices.ExceptionDispatchInfo.Capture(ex); }
            finally { loop.ExitThread(); }
        };
        start.Start();
        Application.Run(loop);
        failure?.Throw();
    }

    // ───────────── utilitarios ─────────────
    private static CodeView View(string text, string path = "t.asm")
    {
        var v = new CodeView { Size = new Size(800, 600) };
        v.SetText(path, text, []);
        return v;
    }

    private static void K(CodeView v, Keys key, int times = 1)
    {
        for (int i = 0; i < times; i++)
        {
            var e = new KeyEventArgs(key);
            KeyDown.Invoke(v, [e]);
        }
    }

    private static void Type(CodeView v, string s)
    {
        foreach (char c in s)
        {
            if (c == '\n') { K(v, Keys.Enter); continue; }
            KeyPress.Invoke(v, [new KeyPressEventArgs(c)]);
        }
    }

    /// <summary>Texto com "|" no cursor (digita o marcador e desfaz).</summary>
    private static string Caret(CodeView v)
    {
        Type(v, "|");
        string t = v.SourceText;
        K(v, Keys.Control | Keys.Z);
        return t;
    }

    private static void Eq(string expected, string actual, string what)
    {
        if (expected != actual) throw new Exception($"{what}: esperado {Show(expected)}, veio {Show(actual)}");
    }

    private static string Show(string s) => "\"" + s.Replace("\r", "\\r").Replace("\n", "\\n").Replace("\t", "\\t") + "\"";

    // ───────────── testes ─────────────
    private static void TestTypingKeepsFinalNewline()
    {
        var v = View("a\n");
        Type(v, "b");
        Eq("ba\n", v.SourceText, "quebra final nao pode dobrar");
        Type(v, "\n");
        Eq("b\na\n", v.SourceText, "Enter");
    }

    private static void TestCrlfPreserved()
    {
        var v = View("x\r\ny\r\n");
        K(v, Keys.End);
        Type(v, "1");
        Eq("x1\r\ny\r\n", v.SourceText, "CRLF");
    }

    private static void TestShiftArrowSelectAndDelete()
    {
        var v = View("abcd\n");
        K(v, Keys.End);
        K(v, Keys.Shift | Keys.Left, 2);
        Eq("cd", v.SelectedText, "Shift+Left");
        K(v, Keys.Delete);
        Eq("ab\n", v.SourceText, "Delete na selecao");
    }

    private static void TestShiftDownSelectsLinesAndBackspace()
    {
        var v = View("l1\nl2\nl3\nl4\n");
        K(v, Keys.Down);
        K(v, Keys.Shift | Keys.Down, 2);
        Eq("l2\nl3\n", v.SelectedText, "Shift+Down");
        K(v, Keys.Back);
        Eq("l1\nl4\n", v.SourceText, "Backspace apaga as linhas");
    }

    private static void TestShiftEndAndHome()
    {
        var v = View("    mov rax, 1\n");
        K(v, Keys.Home);
        Eq("    |mov rax, 1\n", Caret(v), "Home vai ao inicio do texto");
        K(v, Keys.Home);
        Eq("|    mov rax, 1\n", Caret(v), "Home de novo vai a coluna 0");
        K(v, Keys.Shift | Keys.End);
        Eq("    mov rax, 1", v.SelectedText, "Shift+End");
    }

    private static void TestTabIndentsSelectedLinesAndShiftTabUndoes()
    {
        var v = View("a\nb\nc\n");
        K(v, Keys.Shift | Keys.Down, 2);
        K(v, Keys.Tab);
        Eq("    a\n    b\nc\n", v.SourceText, "Tab em 2 linhas");
        Eq("    a\n    b\n", v.SelectedText, "selecao continua nas linhas");
        K(v, Keys.Shift | Keys.Tab);
        Eq("a\nb\nc\n", v.SourceText, "Shift+Tab");
    }

    private static void TestShiftTabWithoutSelection()
    {
        var v = View("      x\n");
        K(v, Keys.End);
        K(v, Keys.Shift | Keys.Tab);
        Eq("  x\n", v.SourceText, "remove ate 4 espacos");
        K(v, Keys.Shift | Keys.Tab);
        Eq("x\n", v.SourceText, "remove o resto");
        Eq("x|\n", Caret(v), "cursor acompanha");
    }

    private static void TestTabGoesToNextStop()
    {
        var v = View("ab\n");
        K(v, Keys.End);
        K(v, Keys.Tab);
        Eq("ab  \n", v.SourceText, "Tab completa ate a coluna 4");
    }

    private static void TestTabFileUsesTabs()
    {
        var v = View("\ta\n\tb\nc\n");
        K(v, Keys.Down, 2);
        K(v, Keys.Tab);
        Eq("\ta\n\tb\n\tc\n", v.SourceText, "arquivo com tabs indenta com tab");
        K(v, Keys.Shift | Keys.Tab);
        Eq("\ta\n\tb\nc\n", v.SourceText, "Shift+Tab tira o tab");
    }

    private static void TestEnterKeepsIndent()
    {
        var v = View("    mov rax, 1\n");
        K(v, Keys.End);
        Type(v, "\nret");
        Eq("    mov rax, 1\n    ret\n", v.SourceText, "Enter mantem a indentacao");
    }

    private static void TestBackspaceInIndentGoesToTabStop()
    {
        var v = View("      x\n");
        K(v, Keys.Home);
        K(v, Keys.Back);
        Eq("    x\n", v.SourceText, "volta 2 (de 6 para 4)");
        K(v, Keys.Back);
        Eq("x\n", v.SourceText, "volta 4");
    }

    private static void TestDuplicateDeleteMoveLines()
    {
        var v = View("a\nb\nc\n");
        K(v, Keys.Down);
        K(v, Keys.Control | Keys.D);
        Eq("a\nb\nb\nc\n", v.SourceText, "Ctrl+D");
        K(v, Keys.Control | Keys.Shift | Keys.K);
        Eq("a\nb\nc\n", v.SourceText, "Ctrl+Shift+K");
        K(v, Keys.Alt | Keys.Up);
        Eq("a\nc\nb\n", v.SourceText, "Alt+Up (cursor ficou em c)");
        K(v, Keys.Alt | Keys.Up, 2);
        Eq("c\na\nb\n", v.SourceText, "Alt+Up para no topo");
        K(v, Keys.Alt | Keys.Down);
        Eq("a\nc\nb\n", v.SourceText, "Alt+Down");
    }

    private static void TestToggleCommentAsmAndC()
    {
        var v = View("    mov rax, 1\n    ret\n");
        K(v, Keys.Control | Keys.A);
        K(v, Keys.Control | Keys.OemQuestion);
        Eq("    ; mov rax, 1\n    ; ret\n", v.SourceText, "comentar asm");
        K(v, Keys.Control | Keys.OemQuestion);
        Eq("    mov rax, 1\n    ret\n", v.SourceText, "descomentar asm");
        var c = View("int x;\n", "t.c");
        K(c, Keys.Control | Keys.OemQuestion);
        Eq("// int x;\n", c.SourceText, "comentar C");
    }

    private static void TestWordMoves()
    {
        var v = View("mov rax, [orbs + 8]\n");
        K(v, Keys.Control | Keys.Right, 2);
        Eq("mov rax|, [orbs + 8]\n", Caret(v), "Ctrl+Right");
        K(v, Keys.Control | Keys.Shift | Keys.Left);
        Eq("rax", v.SelectedText, "Ctrl+Shift+Left");
        K(v, Keys.Control | Keys.Back);
        Eq("mov , [orbs + 8]\n", v.SourceText, "apaga a selecao");
    }

    private static void TestUpDownKeepColumn()
    {
        var v = View("abcdef\nx\nabcdef\n");
        K(v, Keys.Right, 4);
        K(v, Keys.Down, 2);
        Eq("abcdef\nx\nabcd|ef\n", Caret(v), "coluna lembrada ao passar por linha curta");
    }

    private static void TestTabsVisualColumns()
    {
        Eq("    x", CodeView.ExpandTabs("\tx"), "tab expandido");
        Eq("ab  x", CodeView.ExpandTabs("ab\tx"), "tab ate a parada");
        if (CodeView.VisualCol("ab\tx", 3) != 4) throw new Exception("VisualCol");
    }

    private static void TestFindReplaceAndUndo()
    {
        var v = View("mov rax, 1\nMOV rbx, 2\nmov rcx, 3\n");
        if (!v.FindNext("mov", matchCase: false)) throw new Exception("nao achou");
        Eq("mov", v.SelectedText, "primeira ocorrencia");
        Eq("1/3", string.Join("/", new[] { v.MatchInfo("mov", false).Index, v.MatchInfo("mov", false).Count }), "contagem");
        v.FindNext("mov", matchCase: false);
        Eq("MOV", v.SelectedText, "sem diferenciar maiusculas");
        Eq("2", v.MatchInfo("mov", true).Count.ToString(), "diferenciando maiusculas");
        v.FindNext("mov", false, backward: true);
        Eq("mov", v.SelectedText, "anterior");
        int n = v.ReplaceAll("mov", "lea", matchCase: true);
        Eq("2", n.ToString(), "substituir todas");
        Eq("lea rax, 1\nMOV rbx, 2\nlea rcx, 3\n", v.SourceText, "texto substituido");
        K(v, Keys.Control | Keys.Z);
        Eq("mov rax, 1\nMOV rbx, 2\nmov rcx, 3\n", v.SourceText, "um Ctrl+Z desfaz tudo");
    }

    private static void TestReplaceCurrentAdvances()
    {
        var v = View("a a a\n");
        v.FindNext("a", true);
        v.ReplaceCurrent("a", "b", true);
        Eq("b a a\n", v.SourceText, "substitui a atual");
        Eq("a", v.SelectedText, "seleciona a proxima");
    }

    private static void TestSelectLineAndGoTo()
    {
        var v = View("l1\nl2\nl3\n");
        v.GoToLine(2);
        K(v, Keys.Control | Keys.L);
        Eq("l2\n", v.SelectedText, "Ctrl+L");
        K(v, Keys.Control | Keys.L);
        Eq("l2\nl3", v.SelectedText, "Ctrl+L de novo estende");
    }

    private static void TestEscapeClearsSelectionAndArrowCollapses()
    {
        var v = View("abc\n");
        K(v, Keys.Shift | Keys.End);
        K(v, Keys.Left);
        Eq("|abc\n", Caret(v), "Left com selecao vai ao inicio dela");
        K(v, Keys.Shift | Keys.End);
        K(v, Keys.Escape);
        Eq("", v.SelectedText, "Esc limpa a selecao");
    }

    private static void TestGridSortToggleKeepsSelection()
    {
        var g = new NeonGrid { Size = new Size(600, 300) };
        g.AddColumn("Sev.", 66, sort: (a, b) => NeonGrid.SeverityRank(a.Severity).CompareTo(NeonGrid.SeverityRank(b.Severity)));
        g.AddColumn("ID", 80, sort: (a, b) => string.CompareOrdinal(a.Cells[1], b.Cells[1]));
        g.AddColumn("Texto", 200, flex: true);
        g.SetRows([
            new GridRow("aviso", "MEM010", "a") { Severity = "warning" },
            new GridRow("erro", "STK001", "b") { Severity = "error" },
            new GridRow("aviso", "ABI002", "c") { Severity = "warning" },
            new GridRow("erro", "ABI001", "d") { Severity = "error" },
        ]);
        g.SelectedIndex = 2; // ABI002
        g.SortBy(0, false);
        Eq("STK001 ABI001 MEM010 ABI002", string.Join(" ", g.Rows.Select(r => r.Cells[1])), "por severidade, estavel");
        Eq("ABI002", g.SelectedRow!.Cells[1], "selecao acompanha");
        g.SortBy(1, true);
        Eq("STK001 MEM010 ABI002 ABI001", string.Join(" ", g.Rows.Select(r => r.Cells[1])), "por ID decrescente");
        g.SetRows([new GridRow("erro", "Z", "") { Severity = "error" }, new GridRow("erro", "A", "") { Severity = "error" }]);
        Eq("Z A", string.Join(" ", g.Rows.Select(r => r.Cells[1])), "SetRows reaplica a ordem");
        g.SortBy(2, false); // coluna sem ordenacao: ignora
        Eq("1", g.SortOrder.Column.ToString(), "coluna sem Sort nao muda a ordem");
    }

    private static void TestSeverityNamesAndRank()
    {
        Eq("erro aviso info dica fatal", string.Join(" ", new[] { "error", "warning", "info", "hint", "fatal" }.Select(NeonGrid.SeverityLabel)), "nomes");
        if (!(NeonGrid.SeverityRank("error") < NeonGrid.SeverityRank("warning") && NeonGrid.SeverityRank("warning") < NeonGrid.SeverityRank("fatal")))
            throw new Exception("ordem erro < aviso < demais");
    }

    private static void TestChildDoesNotInheritResizeCursor()
    {
        var parent = new Panel { Cursor = Cursors.VSplit };
        var pane = new Pane();
        var grid = new NeonGrid();
        parent.Controls.Add(pane);
        pane.Controls.Add(grid);
        if (pane.Cursor != Cursors.Default || grid.Cursor != Cursors.Default)
            throw new Exception("filho herdou o cursor de redimensionar do pai");
    }

    private static readonly MethodInfo MouseDown = typeof(Control).GetMethod("OnMouseDown", BindingFlags.NonPublic | BindingFlags.Instance)!;

    private static void TestGridHeaderClickAscendingThenDescending()
    {
        var g = new NeonGrid { Size = new Size(600, 300) };
        g.AddColumn("Sev.", 66, sort: (a, b) => NeonGrid.SeverityRank(a.Severity).CompareTo(NeonGrid.SeverityRank(b.Severity)));
        g.AddColumn("Texto", 200, flex: true);
        g.SetRows([new GridRow("aviso", "a") { Severity = "warning" }, new GridRow("erro", "b") { Severity = "error" }]);
        void Click() => MouseDown.Invoke(g, [new MouseEventArgs(MouseButtons.Left, 1, 20, 10, 0)]);
        Click();
        Eq("0 False", $"{g.SortOrder.Column} {g.SortOrder.Descending}", "primeiro clique: crescente");
        Eq("b a", string.Join(" ", g.Rows.Select(r => r.Cells[1])), "erro primeiro");
        Click();
        Eq("0 True", $"{g.SortOrder.Column} {g.SortOrder.Descending}", "segundo clique: decrescente");
    }

    // ───────────── abas que fecham ─────────────
    private static (NeonTabs Tabs, TabItem[] Items, List<string> Closed) Tabs(int width = 1200, bool closable = true)
    {
        var tabs = new NeonTabs { Size = new Size(width, 300), Closable = closable };
        var items = new[] { "a.asm", "b.asm", "c.asm", "d.asm" }.Select(n => tabs.Add(n, new Panel())).ToArray();
        var closed = new List<string>();
        tabs.CloseRequested += list => closed.Add(string.Join(",", list.Select(i => i.Text)));
        return (tabs, items, closed);
    }

    private static void Click(Control c, MouseButtons b, Point p) => MouseDown.Invoke(c, [new MouseEventArgs(b, 1, p.X, p.Y, 0)]);

    private static Point Center(Rectangle r) => new(r.X + r.Width / 2, r.Y + r.Height / 2);

    private static void TestTabCloseSets()
    {
        var (tabs, it, _) = Tabs();
        string S(TabCloseKind k, int i) => string.Join(",", tabs.CloseSet(it[i], k).Select(x => x.Text));
        Eq("b.asm", S(TabCloseKind.This, 1), "esta");
        Eq("a.asm,c.asm,d.asm", S(TabCloseKind.Others, 1), "outras");
        Eq("c.asm,d.asm", S(TabCloseKind.Right, 1), "direita");
        Eq("a.asm", S(TabCloseKind.Left, 1), "esquerda");
        Eq("a.asm,b.asm,c.asm,d.asm", S(TabCloseKind.All, 1), "todas");
        Eq("", S(TabCloseKind.Left, 0), "esquerda da primeira");
        Eq("", S(TabCloseKind.Right, 3), "direita da ultima");
    }

    private static void TestTabMiddleClickClosesWithoutSelecting()
    {
        var (tabs, it, closed) = Tabs();
        Click(tabs, MouseButtons.Middle, Center(tabs.TabBounds(it[2])));
        Eq("c.asm", string.Join("|", closed), "fechadas");
        Eq("a.asm", tabs.Selected?.Text ?? "", "selecao");
    }

    private static void TestTabCloseButton()
    {
        var (tabs, it, closed) = Tabs();
        var tb = tabs.TabBounds(it[1]);
        var x = tabs.CloseBounds(it[1]);
        if (!tb.Contains(x)) throw new Exception($"X fora da aba: {x} em {tb}");
        Click(tabs, MouseButtons.Left, Center(x));
        Eq("b.asm", string.Join("|", closed), "X fecha");
        Eq("a.asm", tabs.Selected?.Text ?? "", "X nao seleciona");
        Click(tabs, MouseButtons.Left, new Point(tb.X + Theme.S(8), Center(tb).Y));
        Eq("b.asm", tabs.Selected?.Text ?? "", "clique no texto seleciona");
        Eq("b.asm", string.Join("|", closed), "clique no texto nao fecha");
    }

    private static void TestTabCloseButtonFitsWhenNarrow()
    {
        var (tabs, it, _) = Tabs(width: Theme.S(220));
        var shown = it.Where(i => !tabs.TabBounds(i).IsEmpty).ToList();
        if (shown.Count == 0) throw new Exception("nenhuma aba visivel na faixa estreita");
        foreach (var i in shown)
            if (!tabs.TabBounds(i).Contains(tabs.CloseBounds(i))) throw new Exception($"X fora da aba estreita {i.Text}");
    }

    private static void TestTabNotClosableIgnoresMiddle()
    {
        var (tabs, it, closed) = Tabs(closable: false);
        Click(tabs, MouseButtons.Middle, Center(tabs.TabBounds(it[2])));
        Eq("", string.Join("|", closed), "sem Closable");
        Eq("a.asm", tabs.Selected?.Text ?? "", "selecao");
        Eq("{X=0,Y=0,Width=0,Height=0}", tabs.CloseBounds(it[0]).ToString(), "sem X");
    }

    private static void TestTabContextMenu()
    {
        var (tabs, it, closed) = Tabs();
        string Enabled(TabItem i) => string.Join(",", tabs.BuildCloseMenu(i).Items.OfType<ToolStripMenuItem>().Select(m => m.Enabled ? "1" : "0"));
        Eq("Fechar esta aba|Fechar outras abas|Fechar abas à direita|Fechar abas à esquerda|Fechar todas as abas",
           string.Join("|", tabs.BuildCloseMenu(it[0]).Items.OfType<ToolStripMenuItem>().Select(m => m.Text)), "opcoes");
        Eq("1,1,1,0,1", Enabled(it[0]), "primeira");
        Eq("1,1,0,1,1", Enabled(it[3]), "ultima");
        foreach (var (i, n) in new[] { (1, "Fechar abas à direita"), (2, "Fechar outras abas"), (2, "Fechar abas à esquerda") })
            tabs.BuildCloseMenu(it[i]).Items.OfType<ToolStripMenuItem>().First(m => m.Text == n).PerformClick();
        Eq("c.asm,d.asm|a.asm,b.asm,d.asm|a.asm,b.asm", string.Join("|", closed), "acoes do menu");
        var single = new NeonTabs { Size = new Size(600, 300), Closable = true };
        var only = single.Add("x.asm", new Panel());
        Eq("1,0,0,0,1", string.Join(",", single.BuildCloseMenu(only).Items.OfType<ToolStripMenuItem>().Select(m => m.Enabled ? "1" : "0")), "aba unica");
    }

    // ───────────── aba Projeto ─────────────
    private static string TempProject()
    {
        string d = Path.Combine(Path.GetTempPath(), "asmdbg-tree-" + Guid.NewGuid().ToString("N")[..8]);
        Directory.CreateDirectory(Path.Combine(d, ".git"));
        Directory.CreateDirectory(Path.Combine(d, "src"));
        File.WriteAllText(Path.Combine(d, "src", "main.asm"), "");
        File.WriteAllText(Path.Combine(d, "b.txt"), "");
        File.WriteAllText(Path.Combine(d, "A.asm"), "");
        File.WriteAllText(Path.Combine(d, ".gitignore"), "");
        return d;
    }

    private static string Names(ProjectTree t) =>
        string.Join(",", t.Rows.Select(r => new string(' ', r.Depth) + (r.IsNew ? "<novo>" : Path.GetFileName(r.Path)) + (r.IsDir ? "/" : "")));

    private static ProjectTree Tree(string root)
    {
        var t = new ProjectTree { Size = new Size(400, 600) };
        t.SetRoot(root);
        return t;
    }

    private static void TestProjectTreeListsFoldersFirstAndHidesGit()
    {
        string d = TempProject();
        try
        {
            var t = Tree(d);
            Eq($"{Path.GetFileName(d)}/, src/, .gitignore, A.asm, b.txt", Names(t), "raiz");
            t.Toggle(Path.Combine(d, "src"));
            Eq($"{Path.GetFileName(d)}/, src/,  main.asm, .gitignore, A.asm, b.txt", Names(t), "src aberta");
            File.WriteAllText(Path.Combine(d, "src", "novo.inc"), "");
            t.Reload();
            Eq($"{Path.GetFileName(d)}/, src/,  main.asm,  novo.inc, .gitignore, A.asm, b.txt", Names(t), "recarga mantem aberta");
        }
        finally { Directory.Delete(d, true); }
    }

    private static void TestProjectTreeCreateCommitsName()
    {
        string d = TempProject();
        try
        {
            var t = Tree(d);
            var got = new List<string>();
            t.BeginCreate(Path.Combine(d, "src"), false, n => { got.Add(n); return null; });
            if (t.EditBox == null) throw new Exception("sem caixa de nome");
            Eq($"{Path.GetFileName(d)}/, src/,  <novo>,  main.asm, .gitignore, A.asm, b.txt", Names(t), "arquivo novo depois das subpastas, antes dos arquivos");
            t.EditBox.Text = "util.asm";
            t.CommitEdit();
            Eq("util.asm", string.Join("|", got), "nome confirmado");
            if (t.EditBox != null) throw new Exception("caixa continua aberta");
            if (t.Rows.Any(r => r.IsNew)) throw new Exception("linha nova ficou");
        }
        finally { Directory.Delete(d, true); }
    }

    private static void TestProjectTreeNewFolderGoesBeforeSubfolders()
    {
        string d = TempProject();
        try
        {
            var t = Tree(d);
            t.BeginCreate(d, true, _ => null);
            Eq($"{Path.GetFileName(d)}/, <novo>/, src/, .gitignore, A.asm, b.txt", Names(t), "pasta nova no topo");
            t.CancelEdit();
            Eq($"{Path.GetFileName(d)}/, src/, .gitignore, A.asm, b.txt", Names(t), "Esc tira a linha");
        }
        finally { Directory.Delete(d, true); }
    }

    private static void TestProjectTreeErrorKeepsTypedName()
    {
        string d = TempProject();
        try
        {
            var t = Tree(d);
            var errors = new List<string>();
            t.ShowError = errors.Add;
            int calls = 0;
            t.BeginCreate(d, false, _ => { calls++; return "Já existe"; });
            t.EditBox!.Text = "A.asm";
            t.CommitEdit();
            Eq("Já existe", string.Join("|", errors), "erro mostrado");
            Eq("A.asm", t.EditBox?.Text ?? "(fechada)", "nome digitado volta para corrigir");
            t.EditBox!.Text = "a:b";
            t.CommitEdit();
            Eq(1, calls, "nome invalido nao chega na operacao");
            if (!errors[1].Contains("':'")) throw new Exception("mensagem de caractere invalido: " + errors[1]);
            t.EditBox!.Text = "";
            t.CommitEdit();
            if (t.EditBox != null || t.Rows.Any(r => r.IsNew)) throw new Exception("nome vazio devia cancelar");
        }
        finally { Directory.Delete(d, true); }
    }

    private static void TestProjectTreeRenameSelectsNameWithoutExtension()
    {
        string d = TempProject();
        try
        {
            var t = Tree(d);
            string a = Path.Combine(d, "A.asm");
            var got = new List<string>();
            t.BeginRename(a, n => { got.Add(n); return null; });
            Eq("A", t.EditBox!.SelectedText, "selecao sem extensao");
            t.EditBox.Text = "A.asm";
            t.CommitEdit();
            Eq("", string.Join("|", got), "mesmo nome nao renomeia");
            t.BeginRename(a, n => { got.Add(n); return null; });
            t.EditBox!.Text = "orb.asm";
            t.CommitEdit();
            Eq("orb.asm", string.Join("|", got), "renomeado");
        }
        finally { Directory.Delete(d, true); }
    }

    private static void TestProjectTreeClickAndKeys()
    {
        string d = TempProject();
        try
        {
            var t = Tree(d);
            var log = new List<string>();
            t.FileActivated += p => log.Add("abrir " + Path.GetFileName(p));
            t.RenameRequested += p => log.Add("F2 " + Path.GetFileName(p));
            t.DeleteRequested += p => log.Add("Del " + Path.GetFileName(p));
            t.ContextRequested += (p, _) => log.Add("menu " + (p == null ? "-" : Path.GetFileName(p)));
            string a = Path.Combine(d, "A.asm");
            Click(t, MouseButtons.Left, Center(t.RowBounds(a)));
            K2(t, Keys.F2);
            K2(t, Keys.Delete);
            Click(t, MouseButtons.Right, Center(t.RowBounds(Path.Combine(d, "b.txt"))));
            Click(t, MouseButtons.Right, new Point(100, 590));
            Click(t, MouseButtons.Left, Center(t.RowBounds(Path.Combine(d, "src"))));
            Eq("abrir A.asm|F2 A.asm|Del A.asm|menu b.txt|menu -", string.Join("|", log), "eventos");
            if (!t.IsExpanded(Path.Combine(d, "src"))) throw new Exception("clique na pasta devia abrir");
            Click(t, MouseButtons.Left, Center(t.RowBounds(d)));
            K2(t, Keys.F2);
            K2(t, Keys.Delete);
            Eq(5, log.Count, "raiz nao renomeia nem exclui");
        }
        finally { Directory.Delete(d, true); }
    }

    private static void K2(Control c, Keys key) => KeyDown.Invoke(c, [new KeyEventArgs(key)]);

    private static void TestValidateName()
    {
        foreach (var bad in new[] { "", " a.asm", "a.asm ", "a/b", "a\\b", "a:b", "x?", "CON", "com1.asm", "nome." , ".."})
            if (ProjectTree.ValidateName(bad) == null) throw new Exception($"devia recusar {Show(bad)}");
        foreach (var ok in new[] { "a.asm", ".gitignore", "CMakeLists.txt", "con2.asm", "my file.inc" })
            if (ProjectTree.ValidateName(ok) is string e) throw new Exception($"recusou {Show(ok)}: {e}");
    }

    private static void TestPathRemap()
    {
        Eq(@"C:\p\src\b.asm", PathOps.Remap(@"C:\p\src\a.asm", @"C:\p\src\a.asm", @"C:\p\src\b.asm") ?? "null", "arquivo");
        Eq(@"C:\p\code\x\a.asm", PathOps.Remap(@"C:\p\src\x\a.asm", @"C:\p\src", @"C:\p\code") ?? "null", "dentro da pasta");
        Eq("null", PathOps.Remap(@"C:\p\src2\a.asm", @"C:\p\src", @"C:\p\code") ?? "null", "prefixo parecido nao conta");
        Eq("null", PathOps.Remap(@"C:\p\other.asm", @"C:\p\src", @"C:\p\code") ?? "null", "fora");
        if (!PathOps.IsUnder(@"C:\P\SRC\a.asm", @"C:\p\src")) throw new Exception("IsUnder ignora caixa");
        Eq("src/a[[]1].asm", PathOps.FnEscape("src/a[1].asm"), "escape [");
        Eq("x[*][?]", PathOps.FnEscape("x*?"), "escape * ?");
    }

    private static void TestSuppressChoices()
    {
        string Keys(string? fn, string? subject) =>
            string.Join("|", MainForm.SuppressChoices("HYG006", "src/a[1].asm", 5, fn, subject).Select(c => c.Key));
        Eq("src/a[[]1].asm:5|src/a[[]1].asm:unused|src/a[[]1].asm:main|src/a[[]1].asm:*|*:*", Keys("main", "unused"), "todos os alcances");
        Eq("src/a[[]1].asm:5|src/a[[]1].asm:*|*:*", Keys(null, "rsi,rdi"), "objeto agrupado e sem funcao");
        Eq("src/a[[]1].asm:5|src/a[[]1].asm:main|src/a[[]1].asm:*|*:*", Keys("main", "main"), "objeto igual a funcao nao repete");
    }

    private static void Eq(int expected, int actual, string what)
    {
        if (expected != actual) throw new Exception($"{what}: esperado {expected}, veio {actual}");
    }

    // ───────────── mapa de registradores ─────────────
    private static void TestRegisterCatalogAliases()
    {
        var ah = RegisterCatalog.Find("ah")!;
        Eq("RAX 8 8 15", $"{ah.Parent} {ah.Bits} {ah.Lo} {ah.Hi}", "AH");
        Eq("12", RegisterCatalog.Slice(ah, 0x1234).ToString("X"), "AH de 0x1234");
        Eq("34", RegisterCatalog.Slice(RegisterCatalog.Find("AL")!, 0x1234).ToString("X"), "AL de 0x1234");
        Eq("89ABCDEF", RegisterCatalog.Slice(RegisterCatalog.Find("eax")!, 0x0123456789ABCDEF).ToString("X"), "EAX");
        Eq("RAX,EAX,AX,AH,AL", string.Join(",", RegisterCatalog.Family("al").Select(r => r.Name)), "familia de AL");
        Eq("R10,R10D,R10W,R10B", string.Join(",", RegisterCatalog.Family("R10W").Select(r => r.Name)), "familia de R10W");
        Eq("R9B", RegisterCatalog.Find("r9l")?.Name ?? "null", "nome Intel r9l");
        Eq("ST(3)", RegisterCatalog.Find("st3")?.Name ?? "null", "st3");
        Eq("RFLAGS", RegisterCatalog.Find("eflags")?.Name ?? "null", "eflags");
        Eq("ZMM17 128", $"{RegisterCatalog.Find("xmm17")!.Parent} {RegisterCatalog.Find("xmm17")!.Bits}", "xmm17");
        if (!RegisterCatalog.Find("xmm17")!.Notes.Any(n => n.Contains("AVX-512"))) throw new Exception("xmm17 devia avisar AVX-512");
        if (!RegisterCatalog.Find("SIL")!.Notes.Any(n => n.Contains("DH"))) throw new Exception("SIL sem REX = DH");
        Eq("null", RegisterCatalog.Find("rzz")?.Name ?? "null", "desconhecido");
        Eq(68, RegisterCatalog.All.Values.Count(r => r.Kind == RegKind.Gpr), "16 GPR x 4 nomes + AH/BH/CH/DH");
        Eq("rax", RegisterCatalog.GdbName(ah) ?? "null", "valor de AH vem de rax");
        if (RegisterCatalog.AbiOf(RegisterCatalog.Find("ecx")!) is not var (win, sysv) || !win.StartsWith("1º") || !sysv.StartsWith("4º"))
            throw new Exception("ABI de RCX");
    }

    private static void TestRegisterMapEveryNameIsClickable()
    {
        var map = new RegisterMapView { Size = new Size(1500, 900) };
        map.LayoutNow();
        var keys = map.Spots.Select(s => s.Key).ToHashSet();
        foreach (var (q, d, w, b, h) in RegisterCatalog.Gprs)
            foreach (var n in new[] { q, d, w, b, h }.Where(n => n != null))
                if (!keys.Contains(n!)) throw new Exception($"{n} sem area clicavel");
        foreach (var n in new[] { "ZMM0", "YMM0", "XMM0", "K0", "K7", "MXCSR", "RIP", "RFLAGS", "CS", "GS", "CR3", "CR8", "DR7", "ST(0)", "ST(7)" })
            if (!keys.Contains(n)) throw new Exception($"{n} sem area clicavel");
        var picked = new List<string>();
        map.SelectedChanged += picked.Add;
        var ah = map.Spots.First(s => s.Key == "AH").Bounds;
        Click(map, MouseButtons.Left, Center(ah));
        Eq("AH", string.Join("|", picked), "clique em AH");
        var plus = map.Spots.First(s => s.Key == "@V+").Bounds;
        Click(map, MouseButtons.Left, Center(plus));
        Eq(1, map.Vector, "seletor do registrador vetorial");
        Eq("AH|XMM1", string.Join("|", picked), "seletor escolhe o XMM do numero");
        map.LayoutNow();
        if (!map.Spots.Any(s => s.Key == "ZMM1")) throw new Exception("barras nao acompanharam o seletor");
        var narrow = new RegisterMapView { Size = new Size(800, 900) };
        narrow.LayoutNow();
        if (narrow.Spots.Count != map.Spots.Count) throw new Exception($"janela estreita perdeu areas: {narrow.Spots.Count} vs {map.Spots.Count}");
        foreach (var s in narrow.Spots)
            if (s.Bounds.Right > 800 || s.Bounds.Width <= 0) throw new Exception($"{s.Key} fora da largura: {s.Bounds}");
    }

    /// <summary>Hover repinta o mapa inteiro: com o buffer em Bitmap eram ~450 ms (texto do GDI convertendo
    /// a imagem a cada chamada); no BufferedGraphics fica em dezenas de ms. Limites folgados de proposito.</summary>
    private static void TestRegisterMapPaintIsFast()
    {
        var map = new RegisterMapView { Size = new Size(1290, 900) };
        map.LayoutNow();
        using var ctx = new BufferedGraphicsContext();
        using var screen = Graphics.FromHwnd(IntPtr.Zero);
        using var target = ctx.Allocate(screen, new Rectangle(0, 0, 1290, 900));
        var paint = typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!;
        var move = typeof(Control).GetMethod("OnMouseMove", BindingFlags.NonPublic | BindingFlags.Instance)!;
        void Paint() => paint.Invoke(map, [new PaintEventArgs(target.Graphics, new Rectangle(0, 0, 1290, 900))]);
        var sw = System.Diagnostics.Stopwatch.StartNew();
        Paint();
        long first = sw.ElapsedMilliseconds;
        var spots = map.Spots.Where(s => !s.Key.StartsWith('@')).Take(30).ToList();
        sw.Restart();
        foreach (var s in spots)
        {
            move.Invoke(map, [new MouseEventArgs(MouseButtons.None, 0, s.Bounds.X + s.Bounds.Width / 2, s.Bounds.Y + s.Bounds.Height / 2, 0)]);
            Paint();
        }
        long hover = sw.ElapsedMilliseconds / spots.Count;
        if (first > 300 || hover > 40) throw new Exception($"mapa lento: primeira pintura {first} ms, hover {hover} ms");
        Console.WriteLine($"mapa: primeira pintura {first} ms, hover {hover} ms");
    }

    private static void TestRegisterMapHoverAndSelectionPaintOverBase()
    {
        var map = new RegisterMapView { Size = new Size(1290, 900) };
        map.LayoutNow();
        var paint = typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!;
        var move = typeof(Control).GetMethod("OnMouseMove", BindingFlags.NonPublic | BindingFlags.Instance)!;
        Color At(Rectangle r)
        {
            using var bmp = new Bitmap(1290, 900);
            using (var g = Graphics.FromImage(bmp)) paint.Invoke(map, [new PaintEventArgs(g, new Rectangle(0, 0, 1290, 900))]);
            return bmp.GetPixel(r.X + Theme.S(5), r.Y + r.Height / 2);
        }
        int Lum(Color c) => c.R + c.G + c.B;
        var rbx = map.Spots.First(s => s.Key == "RBX").Bounds;
        var ebx = map.Spots.First(s => s.Key == "EBX").Bounds;
        var rcx = map.Spots.First(s => s.Key == "RCX").Bounds;
        int before = Lum(At(rbx)), famBefore = Lum(At(ebx)), other = Lum(At(rcx));
        move.Invoke(map, [new MouseEventArgs(MouseButtons.None, 0, rbx.X + rbx.Width / 2, rbx.Y + rbx.Height / 2, 0)]);
        int hot = Lum(At(rbx)), fam = Lum(At(ebx)), otherAfter = Lum(At(rcx));
        if (hot <= before + 30) throw new Exception($"hover nao acendeu RBX: {before} -> {hot}");
        if (fam <= famBefore + 15) throw new Exception($"familia (EBX) nao acendeu: {famBefore} -> {fam}");
        if (otherAfter != other) throw new Exception($"RCX mudou sem ser da familia: {other} -> {otherAfter}");
        map.Select("XMM5");
        if (map.Vector != 5 || !map.Spots.Any(s => s.Key == "ZMM5")) throw new Exception("selecionar XMM5 devia trocar o registrador vetorial da base");
    }
}
