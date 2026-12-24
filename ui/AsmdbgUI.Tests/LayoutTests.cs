using System.Reflection;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Faixa de abas (largura fixa, ‹ › e lista) e modo foco da moldura.</summary>
internal static partial class Program
{
    private static readonly MethodInfo MouseWheel = typeof(Control).GetMethod("OnMouseWheel", BindingFlags.NonPublic | BindingFlags.Instance)!;

    private static (NeonTabs Tabs, List<TabItem> Items) ManyTabs(int count, int width)
    {
        var tabs = new NeonTabs { Size = new Size(Theme.S(width), 300), Closable = true };
        return (tabs, Enumerable.Range(0, count).Select(i => tabs.Add($"f{i}.asm", new Panel())).ToList());
    }

    private static string Shown(NeonTabs tabs) =>
        string.Join(",", tabs.Items.Where(i => !tabs.TabBounds(i).IsEmpty).Select(i => i.Text));

    private static void Press(NeonTabs tabs, NeonTabs.StripButton button) => Click(tabs, MouseButtons.Left, Center(tabs.ButtonBounds(button)));

    private static void TestTabWidthStaysBetweenLimits()
    {
        var (tabs, items) = ManyTabs(2, 1200);
        var longName = tabs.Add(new string('n', 80) + ".asm", new Panel());
        Eq($"{Theme.S(NeonTabs.TabMinWidth)}", $"{tabs.TabBounds(items[0]).Width}", "nome curto: minimo");
        Eq($"{Theme.S(NeonTabs.TabMaxWidth)}", $"{tabs.TabBounds(longName).Width}", "nome longo: maximo");
        int before = tabs.TabBounds(items[0]).Width;
        for (int i = 0; i < 30; i++) tabs.Add($"g{i}.asm", new Panel());
        tabs.Select(items[0]);
        Eq($"{before}", $"{tabs.TabBounds(items[0]).Width}", "muitas abas nao espremem");
    }

    private static void TestTabButtonsOnlyWhenTabsDoNotFit()
    {
        var (tabs, _) = ManyTabs(3, 1200);
        foreach (var b in new[] { NeonTabs.StripButton.Previous, NeonTabs.StripButton.Next, NeonTabs.StripButton.List })
            Eq("True", $"{tabs.ButtonBounds(b).IsEmpty}", $"cabem: sem {b}");
        tabs.Width = Theme.S(300);
        var strip = new Rectangle(0, 0, tabs.Width, NeonTabs.HeaderH);
        var taken = new List<Rectangle>();
        foreach (var b in new[] { NeonTabs.StripButton.Previous, NeonTabs.StripButton.Next, NeonTabs.StripButton.List }) taken.Add(tabs.ButtonBounds(b));
        taken.AddRange(tabs.Items.Select(tabs.TabBounds).Where(r => !r.IsEmpty));
        foreach (var r in taken)
        {
            if (r.IsEmpty || !strip.Contains(r)) throw new Exception($"fora da faixa: {r}");
            if (taken.Any(o => o != r && o.IntersectsWith(r))) throw new Exception($"sobreposto: {r}");
        }
    }

    private static void TestTabArrowsWalkWithoutSelecting()
    {
        var (tabs, items) = ManyTabs(6, 420); // cabem 3
        Eq("f0.asm,f1.asm,f2.asm", Shown(tabs), "inicio");
        Press(tabs, NeonTabs.StripButton.Previous);
        Eq("f0.asm,f1.asm,f2.asm", Shown(tabs), "ja no comeco");
        Press(tabs, NeonTabs.StripButton.Next);
        Eq("f1.asm,f2.asm,f3.asm", Shown(tabs), "uma para a direita");
        for (int i = 0; i < 10; i++) Press(tabs, NeonTabs.StripButton.Next);
        Eq("f3.asm,f4.asm,f5.asm", Shown(tabs), "para na ultima");
        Eq("f0.asm", tabs.Selected?.Text ?? "", "andar nao seleciona");
        MouseWheel.Invoke(tabs, [new MouseEventArgs(MouseButtons.None, 0, 50, 5, 120)]);
        Eq("f2.asm,f3.asm,f4.asm", Shown(tabs), "roda para cima");
        MouseWheel.Invoke(tabs, [new MouseEventArgs(MouseButtons.None, 0, 50, NeonTabs.HeaderH + 5, 120)]);
        Eq("f2.asm,f3.asm,f4.asm", Shown(tabs), "roda fora da faixa");
        tabs.Select(items[0]);
        Eq("f0.asm,f1.asm,f2.asm", Shown(tabs), "reativar a mesma aba traz ela de volta");
    }

    private static void TestActiveTabIsAlwaysRevealed()
    {
        var (tabs, items) = ManyTabs(8, 420);
        void Visible(string what)
        {
            if (tabs.TabBounds(tabs.Selected!).IsEmpty) throw new Exception($"{what}: ativa escondida ({Shown(tabs)})");
        }
        foreach (int i in new[] { 7, 0, 4, 5, 3 }) { tabs.Select(items[i]); Visible($"aba {i}"); }
        tabs.Select(items[7]);
        tabs.Width = Theme.S(200); Visible("faixa estreita");
        tabs.Width = Theme.S(60); Visible("faixa minima");
        tabs.Width = Theme.S(420); Visible("faixa de volta");
        tabs.Remove(items[7]); Visible("ativa fechada");
        Eq("f4.asm,f5.asm,f6.asm", Shown(tabs), "sem buraco no fim");
        tabs.Selected!.Text = new string('x', 60) + " *";
        tabs.Refresh(tabs.Selected); Visible("texto cresceu");
    }

    private static void TestTabListMenu()
    {
        var (tabs, items) = ManyTabs(6, 420);
        items[1].Text = "main.asm"; items[1].Tip = @"C:\p\src\main.asm";
        items[4].Text = "main.asm *"; items[4].Tip = @"C:\p\lib\main.asm";
        items[5].Text = "a&b.asm";
        var menu = tabs.BuildListMenu();
        Eq("●  f0.asm|    main.asm  ·  src|    f2.asm|    f3.asm|    main.asm *  ·  lib|    a&&b.asm",
           string.Join("|", menu.Items.Cast<ToolStripItem>().Select(i => i.Text)), "lista");
        menu.Items[5].PerformClick();
        Eq("a&b.asm", tabs.Selected?.Text ?? "", "escolhida");
        if (tabs.TabBounds(items[5]).IsEmpty) throw new Exception("escolhida na lista ficou escondida");
    }

    private static void TestFixedTabsKeepTheirTextWidth()
    {
        var tabs = new NeonTabs { Size = new Size(Theme.S(226), 300), TabPadding = 6 };
        foreach (string n in new[] { "Arquivos", "Funções", "Projeto" }) tabs.Add(n, new Panel());
        Eq("Arquivos,Funções,Projeto", Shown(tabs), "as da esquerda cabem na largura padrao");
        Eq("True", $"{tabs.ButtonBounds(NeonTabs.StripButton.List).IsEmpty}", "sem lista");
    }

    private static void TestFocusModeHidesEverythingButCodeAndBar()
    {
        Pane side = new(), code = new(), regs = new(), frames = new(), stack = new(), bottom = new();
        var top = new TopBar();
        var status = new StatusView();
        using var form = new Form { ShowInTaskbar = false, StartPosition = FormStartPosition.Manual, Location = new Point(-5000, 0), ClientSize = new Size(1400, 900) };
        var shell = new ShellLayout(top, status, side, code, regs, frames, stack, bottom) { Dock = DockStyle.Fill };
        form.Controls.Add(shell);
        form.Show();
        Control[] all = [top, status, side, code, regs, frames, stack, bottom];
        string Layout() => string.Join(" ", all.Select(c => $"{c.Visible}{c.Bounds}"));
        string before = Layout();
        shell.FocusMode = true;
        Eq("True,False,False,True,False,False,False,False", string.Join(",", all.Select(c => c.Visible)), "visiveis");
        int pad = Theme.S(8);
        Eq($"{pad} {shell.Width - pad} {shell.Height - pad}", $"{code.Left} {code.Right} {code.Bottom}", "codigo ocupa o resto");
        if (code.Top < top.Top + TopBar.BarH) throw new Exception("codigo embaixo da barra");
        form.ClientSize = new Size(1000, 700);
        Eq($"{shell.Width - pad} {shell.Height - pad}", $"{code.Right} {code.Bottom}", "acompanha a janela");
        form.ClientSize = new Size(1400, 900);
        shell.FocusMode = false;
        Eq(before, Layout(), "volta como estava");
    }
}
