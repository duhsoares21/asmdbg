using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>E4: historico de navegacao (Alt+Esquerda / Alt+Direita).</summary>
internal static partial class Program
{
    private static void TestNavHistory()
    {
        var h = new NavHistory();
        if (h.Back() != null || h.Forward() != null) throw new Exception("vazio");
        h.Jump(("a.asm", 10, 0), ("b.asm", 5, 2));
        h.Jump(("b.asm", 5, 2), ("c.inc", 1, 0));     // origem igual ao ultimo destino: nao repete
        if (h.Count != 3) throw new Exception("itens: " + h.Count);
        if (h.Back() is not ("b.asm", 5, 2)) throw new Exception("volta 1");
        if (h.Back() is not ("a.asm", 10, 0)) throw new Exception("volta 2");
        if (h.Back() != null) throw new Exception("inicio");
        if (h.Forward() is not ("b.asm", 5, 2)) throw new Exception("avanca");
        h.Jump(("b.asm", 7, 0), ("d.asm", 3, 0));     // pulo novo descarta c.inc
        if (h.Forward() != null || h.Count != 4) throw new Exception("descartar a frente: " + h.Count);
        if (h.Back() is not ("b.asm", 7, 0)) throw new Exception("volta para a origem do pulo novo");
        for (int i = 0; i < 200; i++) h.Jump(("x", i, 0), ("y", i, 0));
        if (h.Count != NavHistory.Limit) throw new Exception("limite");
    }
}
