using System.Reflection;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Testes da edicao do CodeView: as teclas entram pelo OnKeyDown/OnKeyPress com os modificadores
/// no KeyData (como o WinForms entrega), sem janela nem area de transferencia.</summary>
internal static class Program
{
    private static int _failed, _passed;
    private static readonly MethodInfo KeyDown = typeof(Control).GetMethod("OnKeyDown", BindingFlags.NonPublic | BindingFlags.Instance)!;
    private static readonly MethodInfo KeyPress = typeof(Control).GetMethod("OnKeyPress", BindingFlags.NonPublic | BindingFlags.Instance)!;

    [STAThread]
    private static int Main()
    {
        using (var g = Graphics.FromHwnd(IntPtr.Zero)) Theme.Init(g.DpiX);
        foreach (var m in typeof(Program).GetMethods(BindingFlags.NonPublic | BindingFlags.Static).Where(m => m.Name.StartsWith("Test", StringComparison.Ordinal)))
        {
            try { m.Invoke(null, null); _passed++; }
            catch (TargetInvocationException ex) { _failed++; Console.WriteLine($"FALHOU {m.Name}: {ex.InnerException?.Message}"); }
        }
        Console.WriteLine($"{_passed} ok, {_failed} falharam");
        return _failed == 0 ? 0 : 1;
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
        var v = View("mov rax, [balls + 8]\n");
        K(v, Keys.Control | Keys.Right, 2);
        Eq("mov rax|, [balls + 8]\n", Caret(v), "Ctrl+Right");
        K(v, Keys.Control | Keys.Shift | Keys.Left);
        Eq("rax", v.SelectedText, "Ctrl+Shift+Left");
        K(v, Keys.Control | Keys.Back);
        Eq("mov , [balls + 8]\n", v.SourceText, "apaga a selecao");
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
        var (tabs, it, _) = Tabs(width: 220);
        foreach (var i in it)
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
}
