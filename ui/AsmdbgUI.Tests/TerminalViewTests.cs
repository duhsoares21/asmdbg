using System.Drawing.Imaging;
using System.Reflection;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Parte visual do terminal: shells, cores, teclas que ficam no asmdbg, painel de abas, selecao e rolagem.</summary>
internal static partial class Program
{
    private static readonly TerminalShell PlainCmd = new("CMD", Path.Combine(Environment.SystemDirectory, "cmd.exe"), "/d /q /k prompt $G");

    private static void TestTerminalShellsInOrder()
    {
        string Names(params string[] files) =>
            string.Join("|", TerminalShells.Find(@"relativa;""C:\com aspas"";D:\store", @"C:\PF", @"C:\Sys", f => files.Contains(f)).Select(s => $"{s.Name}={s.Program}"));
        const string windows = @"C:\Sys\WindowsPowerShell\v1.0\powershell.exe", cmd = @"C:\Sys\cmd.exe";
        Eq(@"PowerShell 7=C:\com aspas\pwsh.exe|Windows PowerShell=" + windows + "|CMD=" + cmd, Names(cmd, windows, @"C:\com aspas\pwsh.exe", @"C:\PF\PowerShell\7\pwsh.exe"), "todos");
        Eq(@"PowerShell 7=C:\PF\PowerShell\7\pwsh.exe|CMD=" + cmd, Names(cmd, @"C:\PF\PowerShell\7\pwsh.exe"), "pwsh so na pasta do instalador");
        Eq("CMD=" + cmd, Names(cmd, @"relativa\pwsh.exe"), "pasta relativa no PATH nao vale");
    }

    private static void TestTerminalColorsAreReadable()
    {
        foreach (var p in Palette.All)
            InTheme(p, () =>
            {
                Eq("16", $"{p.Ansi.Length}", p.Id);
                for (int back = -1; back < 16; back++)
                    for (int fore = 0; fore < 256; fore++)
                    {
                        var b = back < 0 ? Theme.Panel : p.Ansi[back];
                        var f = TerminalColors.Readable(TerminalColors.Of(TerminalColor.Indexed(fore), Theme.Ink), b);
                        if (Contrast(f, b) < 4.5) throw new Exception($"{p.Id}: {fore} sobre {back} = {Contrast(f, b):0.00}");
                    }
            });
        Eq("Color [A=255, R=255, G=135, B=0]", TerminalColors.Of(TerminalColor.Indexed(208), Color.Red).ToString(), "cubo");
        Eq("Color [A=255, R=238, G=238, B=238]", TerminalColors.Of(TerminalColor.Indexed(255), Color.Red).ToString(), "cinza");
    }

    private static void TestTerminalKeysThatStayInTheApp()
    {
        foreach (var k in new[] { Keys.F5, Keys.Shift | Keys.F5, Keys.Control | Keys.F5, Keys.F6, Keys.F10, Keys.F11, Keys.Alt | Keys.F4, Keys.Alt | Keys.Shift | Keys.Enter,
            Keys.Control | Keys.Shift | Keys.F, Keys.Control | Keys.Oemtilde, Keys.Control | Keys.Shift | Keys.Oemtilde })
            if (!TerminalView.IsAppKey(k)) throw new Exception("foi para o shell: " + k);
        foreach (var k in new[] { Keys.F1, Keys.F7, Keys.Escape, Keys.Tab, Keys.Control | Keys.S, Keys.Control | Keys.F, Keys.Control | Keys.N, Keys.Alt | Keys.Left, Keys.Shift | Keys.Enter,
            Keys.Oemtilde, Keys.Control | Keys.Alt | Keys.Oemtilde, Keys.Space, Keys.F4 })
            if (TerminalView.IsAppKey(k)) throw new Exception("ficou no asmdbg: " + k);
    }

    /// <summary>Painel dentro de uma janela fora da tela, com a pasta do projeto trocavel.</summary>
    private static void WithTerminals(Action<TerminalPanel, Action<string?>> body)
    {
        string? folder = Path.GetTempPath();
        using var form = new Form { ShowInTaskbar = false, StartPosition = FormStartPosition.Manual, Location = new Point(-4000, 0), ClientSize = new Size(700, 300) };
        var panel = new TerminalPanel(() => folder) { Dock = DockStyle.Fill };
        form.Controls.Add(panel);
        form.Show();
        try { body(panel, f => folder = f); }
        finally { foreach (var v in panel.Views.ToList()) panel.Close(v); }
    }

    private static void PumpUntil(Func<bool> condition, string what) => WaitFor(() => { Application.DoEvents(); return condition(); }, what);

    private static TerminalView OpenCmd(TerminalPanel panel)
    {
        panel.OpenNew(PlainCmd);
        var view = panel.Current ?? throw new Exception("nao abriu");
        PumpUntil(() => AllText(view.Session!).Contains('>'), "o prompt");
        return view;
    }

    private static string TabNames(TerminalPanel panel) => string.Join("|", panel.Tabs.Items.Select(i => i.Text));

    private static void TestTerminalPanelTabs() => WithTerminals((panel, setFolder) =>
    {
        string status = "";
        panel.Status += s => status = s;
        setFolder(null);
        panel.Activate();
        if (panel.Current != null || !status.Contains("abra um projeto", StringComparison.Ordinal)) throw new Exception("sem projeto: " + status);
        setFolder(Path.GetTempPath());
        var first = OpenCmd(panel);
        var second = OpenCmd(panel);
        OpenCmd(panel);
        Eq("CMD|CMD 2|CMD 3", TabNames(panel), "nomes");
        panel.Close(second);
        OpenCmd(panel);
        Eq("CMD|CMD 3|CMD 2", TabNames(panel), "o nome livre volta");
        setFolder(Environment.SystemDirectory);
        panel.ProjectChanged();
        string old = " · " + Path.GetFileName(Path.TrimEndingDirectorySeparator(Path.GetTempPath()));
        Eq($"CMD{old}|CMD 3{old}|CMD 2{old}", TabNames(panel), "de outro projeto");
        setFolder(Path.GetTempPath());
        panel.ProjectChanged();
        Eq("CMD|CMD 3|CMD 2", TabNames(panel), "de volta ao projeto");

        // os botoes nao ficam por cima de nenhuma aba
        for (int i = 0; i < 4; i++) OpenCmd(panel);
        int limit = panel.Controls.OfType<NeonButton>().Min(b => b.Left);
        foreach (var item in panel.Tabs.Items)
            if (panel.Tabs.TabBounds(item).Right > limit) throw new Exception("aba embaixo dos botoes");
        if (panel.Tabs.ButtonBounds(NeonTabs.StripButton.List).Right > limit) throw new Exception("lista embaixo dos botoes");

        // exit 0 fecha a aba; com erro ela fica, e Enter fecha
        first.Session!.Send("exit 0\r");
        PumpUntil(() => !panel.Views.Contains(first), "exit 0 fechar a aba");
        var failed = panel.Current!;
        failed.Session!.Send("exit 3\r");
        PumpUntil(() => failed.ExitCode == 3, "exit 3");
        if (!panel.Views.Contains(failed)) throw new Exception("com erro a aba nao pode sumir");
        KeyDown.Invoke(failed, [new KeyEventArgs(Keys.Enter)]);
        if (panel.Views.Contains(failed)) throw new Exception("Enter nao fechou");

        panel.OpenNew(new TerminalShell("X", @"C:\nao-existe-asmdbg.exe", ""));
        if (!status.Contains("X não abriu", StringComparison.Ordinal) || TabNames(panel).Contains('X')) throw new Exception("shell que nao abre: " + status);
    });

    private static void TestTerminalViewSelectionAndScroll() => WithTerminals((panel, _) =>
    {
        var view = OpenCmd(panel);
        void Invoke(string name, object arg) => typeof(Control).GetMethod(name, BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(view, [arg]);
        void Mouse(string name, Point p) => Invoke(name, new MouseEventArgs(MouseButtons.Left, 1, p.X, p.Y, 0));
        var cellBounds = typeof(TerminalView).GetMethod("CellBounds", BindingFlags.NonPublic | BindingFlags.Instance)!;
        Point Cell(int x, int y) { var r = (Rectangle)cellBounds.Invoke(view, [x, y])!; return new Point(r.X + 1, r.Y + r.Height / 2); }
        Bitmap Paint()
        {
            var bmp = new Bitmap(view.Width, view.Height, PixelFormat.Format32bppArgb);
            view.DrawToBitmap(bmp, new Rectangle(Point.Empty, view.Size));
            return bmp;
        }
        var screen = view.Session!.Screen;
        KeyPress.Invoke(view, [new KeyPressEventArgs('c')]);
        view.Session.Send("ls & for /l %i in (1,1,60) do @echo linha %i fim\r");
        PumpUntil(() => AllText(view.Session).Contains("linha 60 fim\r\n", StringComparison.Ordinal) && screen.CursorX == 1, "o laco");
        Application.DoEvents();

        int row = Enumerable.Range(0, screen.Rows).First(y => screen.ScreenLine(y).ToString() == "linha 59 fim");
        Mouse("OnMouseDown", Cell(0, row));
        Mouse("OnMouseMove", Cell(5, row + 1));
        Mouse("OnMouseUp", Cell(5, row + 1));
        Eq("linha 59 fim\r\nlinha", view.SelectedText, "arrastar");

        // sai mais texto: a selecao continua no mesmo texto
        view.Session.Send("echo novo\r");
        PumpUntil(() => AllText(view.Session).Contains("\r\nnovo\r\n", StringComparison.Ordinal), "novo");
        Eq("linha 59 fim\r\nlinha", view.SelectedText, "depois de rolar");

        // clique duplo pega a palavra; triplo, a linha
        row = Enumerable.Range(0, screen.Rows).First(y => screen.ScreenLine(y).ToString() == "linha 60 fim");
        Thread.Sleep(SystemInformation.DoubleClickTime + 50);
        Mouse("OnMouseDown", Cell(6, row)); Mouse("OnMouseUp", Cell(6, row));
        Eq("", view.SelectedText, "clique simples tira a selecao");
        Mouse("OnMouseDown", Cell(6, row)); Mouse("OnMouseUp", Cell(6, row));
        Eq("60", view.SelectedText, "clique duplo");
        Mouse("OnMouseDown", Cell(6, row)); Mouse("OnMouseUp", Cell(6, row));
        Eq("linha 60 fim", view.SelectedText, "clique triplo");

        // rolar para cima mostra o historico e segura a posicao; digitar volta ao fim
        var scroll = view.Controls.OfType<NeonScrollBar>().Single();
        int end = scroll.Value;
        KeyDown.Invoke(view, [new KeyEventArgs(Keys.Shift | Keys.PageUp)]);
        int held = scroll.Value;
        if (held >= end) throw new Exception($"nao rolou: {held} de {end}");
        view.Session.Send("echo mais\r");
        PumpUntil(() => AllText(view.Session).Contains("\r\nmais\r\n", StringComparison.Ordinal), "mais");
        for (int i = 0; i < 5; i++) { Thread.Sleep(10); Application.DoEvents(); }
        Eq($"{held}", $"{scroll.Value}", "a saida nova nao puxa a tela");
        using (var away = Paint()) { }
        KeyPress.Invoke(view, [new KeyPressEventArgs('x')]);
        Eq($"{scroll.MaxValue}", $"{scroll.Value}", "digitar volta ao fim");
        Eq("", view.SelectedText, "digitar tira a selecao");

        // mudar o tamanho chega ao shell
        int columns = screen.Columns;
        panel.FindForm()!.ClientSize = new Size(500, 220);
        PumpUntil(() => screen.Columns < columns, "o tamanho novo");
        using var small = Paint();
        int painted = 0;
        for (int y = 0; y < small.Height; y++) for (int x = 0; x < small.Width; x++) if (small.GetPixel(x, y).ToArgb() != Theme.Panel.ToArgb()) painted++;
        if (painted < 100) throw new Exception("nada pintado");
    });
}
