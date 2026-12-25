using System.Reflection;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Barra de acoes: rotulo embaixo do icone, menus ▾, falta de espaco e botoes de DOS.</summary>
internal static partial class Program
{
    private static readonly MethodInfo MouseUp = typeof(Control).GetMethod("OnMouseUp", BindingFlags.NonPublic | BindingFlags.Instance)!;

    private static T Private<T>(object owner, string field) =>
        (T)owner.GetType().GetField(field, BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(owner)!;

    /// <summary>A barra do MainForm fora da moldura, que senao devolve a largura dela a cada mudanca.</summary>
    private static TopBar LooseBar(MainForm form)
    {
        var bar = Private<TopBar>(form, "_top");
        bar.Parent = null;
        return bar;
    }

    private static void ClickBar(TopBar bar, Rectangle at)
    {
        Click(bar, MouseButtons.Left, Center(at));
        MouseUp.Invoke(bar, [new MouseEventArgs(MouseButtons.Left, 1, Center(at).X, Center(at).Y, 0)]);
    }

    private static List<BarButton> ShownButtons(TopBar bar) => bar.ShownGroups.SelectMany(g => g).ToList();

    private static HashSet<string> Reachable(TopBar bar) => ShownButtons(bar).SelectMany(b => b.Menu.Prepend(b)).Concat(bar.OverflowItems())
        .Where(b => b is { Visible: true } && b.Icon != BarIcon.More).Select(b => b!.Label).ToHashSet();

    private static void TestBarNeverCutsOrLosesActions()
    {
        using var form = new MainForm([]);
        var bar = LooseBar(form);
        var dosOnly = new[] { "_btnBack", "_btnBackCont", "_btnDos" }.Select(n => Private<BarButton>(form, n)).ToList();
        foreach (bool dos in new[] { false, true })
        {
            foreach (var b in dosOnly) b.Visible = dos;
            bar.Refresh(relayout: true);
            bar.Width = Theme.S(3000);
            var all = Reachable(bar);
            Eq(dos ? 32 : 29, all.Count, "acoes");
            for (int width = 3000; width >= 760; width -= 20)
            {
                bar.Width = Theme.S(width);
                foreach (var state in Enum.GetValues<RunState>())
                {
                    bar.State = state;
                    var spots = ShownButtons(bar).SelectMany(b => new[] { b.Bounds, b.CaretBounds }).Where(r => !r.IsEmpty).ToList();
                    for (int i = 1; i < spots.Count; i++)
                        if (spots[i].Left < spots[i - 1].Right) throw new Exception($"{width}: botoes sobrepostos");
                    if (spots[^1].Right > bar.PillBounds.Left) throw new Exception($"{width} {state}: botao embaixo da pilula");
                    if (spots[0].Left < bar.LogoBounds.Right) throw new Exception($"{width}: botao em cima do logo");
                    if (!Reachable(bar).SetEquals(all)) throw new Exception($"{width}: sumiu {string.Join(",", all.Except(Reachable(bar)))}");
                }
            }
        }
    }

    private static void TestBarKeepsMainLabelsLonger()
    {
        using var form = new MainForm([]);
        var bar = LooseBar(form);
        string Labeled(int width)
        {
            bar.Width = Theme.S(width);
            Eq($"{Theme.S(width)}", $"{bar.Width}", "largura pedida");
            return string.Join(",", ShownButtons(bar).Where(b => b.ShowLabel).Select(b => b.Label));
        }
        bar.Width = Theme.S(3000);
        if (ShownButtons(bar).Any(b => !b.ShowLabel)) throw new Exception("com espaco todos tem rotulo");
        string previous = Labeled(3000);
        for (int width = 2980; width >= 760; width -= 20)
        {
            string now = Labeled(width);
            if (now.Split(',', StringSplitOptions.RemoveEmptyEntries).Except(previous.Split(',')).Any()) throw new Exception($"{width}: rotulo voltou ao estreitar");
            previous = now;
        }
        Eq("Debug,Executar,Entrar,Passar,Sair,Gravar", Enumerable.Range(0, 112).Select(i => Labeled(2980 - 20 * i)).First(l => !l.Contains("Analisar")), "os principais ficam");
    }

    private static void TestBarDoesNotMoveWhenStateOrLabelChanges()
    {
        using var form = new MainForm([]);
        var bar = LooseBar(form);
        var run = Private<BarButton>(form, "_btnRun");
        var type = Private<BarButton>(form, "_btnBuildType");
        foreach (int width in new[] { 1900, 1600, 1280, 1024 })
        {
            bar.Width = Theme.S(width);
            string Where() => string.Join(" ", ShownButtons(bar).Select(b => b.Bounds));
            string before = Where();
            foreach (var state in Enum.GetValues<RunState>())
            {
                bar.State = state;
                run.Label = state == RunState.Stopped ? "Continuar" : "Executar";
                type.Label = state == RunState.Crash ? "Release" : "Debug";
                bar.Refresh(relayout: true);
                Eq(before, Where(), $"{width} {state}");
            }
        }
    }

    private static void TestBarHidesDosButtonsOutsideDos()
    {
        using var form = new MainForm([]);
        var target = typeof(MainForm).GetField("_target", BindingFlags.NonPublic | BindingFlags.Instance)!;
        var update = typeof(MainForm).GetMethod("UpdateButtons", BindingFlags.NonPublic | BindingFlags.Instance)!;
        var bar = LooseBar(form);
        bar.Width = Theme.S(3000);
        foreach (var (kind, shown) in new[] { ((string?)null, false), ("com", true), ("exe", true), ("win64", false) })
        {
            target.SetValue(form, kind);
            update.Invoke(form, null);
            var labels = ShownButtons(bar).Select(b => b.Label).ToList();
            foreach (var n in new[] { "Voltar", "Voltar até", "Tela DOS" }) Eq($"{shown}", $"{labels.Contains(n)}", $"{kind}: {n}");
        }
    }

    private static void TestBarCaretOpensMenuAndButtonRuns()
    {
        var log = new List<string>();
        BarButton Make(string name, string kbd = "", BarButton?[]? menu = null) =>
            new(BarIcon.Save, name, name, () => Task.CompletedTask, kbd) { Menu = menu ?? [] };
        var child = Make("filho", "^F5");
        var off = Make("desligado", "⇧F11");
        off.Enabled = false;
        var hidden = Make("oculto");
        hidden.Visible = false;
        var owner = Make("dono", "", [child, null, off, hidden]);
        var bar = new TopBar { Size = new Size(Theme.S(1200), Theme.S(63)) };
        bar.SetGroups([[owner]]);
        bar.ButtonClicked += b => log.Add(b.Label);
        ClickBar(bar, bar.ShownGroups[0][0].Bounds);
        Eq("dono", string.Join("|", log), "clique no botao");
        owner.Enabled = false;
        ClickBar(bar, owner.Bounds);
        Eq("dono", string.Join("|", log), "desabilitado nao dispara");
        using var menu = bar.BuildMenu(owner.Menu);
        Eq("filho/Ctrl+F5/True|-|desligado/Shift+F11/False", string.Join("|", menu.Items.Cast<ToolStripItem>()
            .Select(i => i is ToolStripMenuItem m ? $"{m.Text}/{m.ShortcutKeyDisplayString}/{m.Enabled}" : "-")), "itens");
        menu.Items[0].PerformClick();
        Eq("dono|filho", string.Join("|", log), "clique no menu");
    }

    private static void TestBarIconsFitTheGrid()
    {
        foreach (var icon in Enum.GetValues<BarIcon>())
        {
            var r = BarIcons.Bounds(icon);
            if (r.Left < 1.5f || r.Top < 0.7f || r.Right > 22.5f || r.Bottom > 22.5f || r.Width + r.Height < 8) throw new Exception($"{icon}: {r}");
            using var bmp = new Bitmap(24, 24);
            using (var g = Graphics.FromImage(bmp)) BarIcons.Draw(g, icon, new RectangleF(0, 0, 24, 24), Color.White);
            if (!Enumerable.Range(0, 576).Any(i => bmp.GetPixel(i % 24, i / 24).A > 200)) throw new Exception($"{icon}: nada desenhado");
        }
    }
}
