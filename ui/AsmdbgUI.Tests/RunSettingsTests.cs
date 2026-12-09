using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>E3: linha de argumentos e janela de execucao.</summary>
internal static partial class Program
{
    private static void TestArgLineSplitJoin()
    {
        var a = ArgLine.Split("um \"dois tres\" quatro\\\"x \"\"  ");
        if (string.Join("|", a) != "um|dois tres|quatro\"x|") throw new Exception("split: " + string.Join("|", a));
        string j = ArgLine.Join(a);
        if (j != "um \"dois tres\" \"quatro\\\"x\" \"\"") throw new Exception("join: " + j);
        if (string.Join("|", ArgLine.Split(j)) != string.Join("|", a)) throw new Exception("ida e volta");
        if (ArgLine.Split("   ").Count != 0) throw new Exception("vazio");
    }

    private static void TestRunSettingsDialogSubmit()
    {
        List<string>? got = null;
        string? gotDir = null;
        string? err = "pasta de trabalho nao existe: X";
        using var dlg = new RunSettingsDialog(["a b", "c"], "wd", @"C:\p\wd", (a, d) => { got = a; gotDir = d; return Task.FromResult(err); });
        if (dlg.ArgsBox.Text != "\"a b\" c" || dlg.DirBox.Text != "wd") throw new Exception("inicial: " + dlg.ArgsBox.Text);
        dlg.ArgsBox.Text = "x \"y z\"";
        dlg.Submit().GetAwaiter().GetResult();
        if (dlg.ErrorText != err || dlg.SavedArgs != null) throw new Exception("erro do servidor");
        err = null;
        dlg.Submit().GetAwaiter().GetResult();
        if (got == null || string.Join("|", got) != "x|y z" || gotDir != "wd" || dlg.DialogResult != DialogResult.OK) throw new Exception("salvar");
    }
}
