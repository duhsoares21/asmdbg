using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>E6: recolher blocos (asm e C) e navegacao com linhas escondidas.</summary>
internal static partial class Program
{
    private const string FoldAsm = "section .data\nx: dd 0\n\nsection .text\nmain:\n    mov eax, 1\n.loop:\n    dec eax\n    jnz .loop\n    ret\n\nOther:\n    ret\n%macro M 1\n    push %1\n%endmacro\n";

    private static void TestFoldRegionsAsmAndC()
    {
        var v = View(FoldAsm);
        var regs = v.FoldRegions.ToList();
        string got = string.Join(" ", regs.Select(r => $"{r.Start}-{r.End}"));
        // section .data (1-2), section .text (4-13, sem as linhas em branco do fim), main (5-10), Other (12-13), %macro (14-16)
        foreach (var want in new[] { "1-2", "4-13", "5-10", "12-13", "14-16" })
            if (!regs.Any(r => $"{r.Start}-{r.End}" == want)) throw new Exception("regioes asm: " + got);
        if (regs.Any(r => r.Start == 7)) throw new Exception("label local nao abre bloco: " + got);
        var c = View("int f(void)\n{\n    if (x) {\n        y();\n    }\n    return 0; /* } */\n}\nint g(void) { return \"}\"[0]; }\n", "t.c");
        got = string.Join(" ", c.FoldRegions.Select(r => $"{r.Start}-{r.End}"));
        if (got != "1-7 3-5") throw new Exception("regioes C: " + got);
    }

    private static void TestFoldHidesAndNavigates()
    {
        var v = View(FoldAsm);
        if (!v.ToggleFold(5) || !v.IsFolded(5)) throw new Exception("recolher main");
        if (!v.IsLineHidden(6) || !v.IsLineHidden(10) || v.IsLineHidden(11) || v.IsLineHidden(5)) throw new Exception("linhas escondidas");
        if (v.VisibleRowCount != 16 - 5) throw new Exception("linhas visiveis: " + v.VisibleRowCount);
        if (v.ToggleFold(6)) throw new Exception("linha sem bloco");
        K(v, Keys.Down, 4);                               // 1 -> 5 (main)
        if (v.CaretLine != 5) throw new Exception("desce ate main: " + v.CaretLine);
        K(v, Keys.Down);                                  // pula o corpo recolhido
        if (v.CaretLine != 11) throw new Exception("pula o bloco: " + v.CaretLine);
        K(v, Keys.Up);
        if (v.CaretLine != 5) throw new Exception("sobe por cima do bloco: " + v.CaretLine);
        v.Select(8, 4, 3);                                // busca/F12 dentro do bloco abre o bloco
        if (v.IsFolded(5) || v.IsLineHidden(8)) throw new Exception("ir para linha escondida abre o bloco");
        v.FoldAll(true);
        if (!v.IsFolded(4) || !v.IsFolded(14)) throw new Exception("recolher tudo");
        v.SetCurrentLine(9);                              // parada do depurador dentro do bloco
        if (v.IsLineHidden(9)) throw new Exception("linha atual do depurador fica visivel");
        v.FoldAll(false);
        if (v.VisibleRowCount != 16) throw new Exception("abrir tudo");
    }

    private static void TestFoldKeyboardAndEdit()
    {
        var v = View(FoldAsm);
        v.Select(8, 0, 0);
        K(v, Keys.Control | Keys.Shift | Keys.OemMinus);  // recolhe o bloco mais interno (main)
        if (!v.IsFolded(5) || v.CaretLine != 5) throw new Exception("Ctrl+Shift+- recolhe e leva o cursor ao inicio");
        K(v, Keys.Control | Keys.Shift | Keys.Oemplus);
        if (v.IsFolded(5)) throw new Exception("Ctrl+Shift++ abre");
        v.ToggleFold(12);
        v.Select(1, 0, 0);
        Type(v, "; novo\n");                              // edicao acima: o bloco continua (mesmo inicio nao existe mais)
        if (v.FoldRegions.All(r => r.Start != 13)) throw new Exception("regioes refeitas depois da edicao");
    }
}
