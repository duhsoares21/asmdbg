using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>C10b: aba Variáveis (árvore aberta sob demanda, aberturas lembradas por função, destaque do que
/// mudou) e as linhas da memória tipada, com servidor falso nas respostas do asmdbg.exe.</summary>
internal static partial class Program
{
    private static string FrameVariables(string function, int r) => $$"""
    {"frame": 1, "func": "{{function}}", "where": "v.c:17", "note": null, "variables": [
      {"name": "argc", "expr": "argc", "type": "int", "value": "1", "arg": true, "expand": false},
      {"name": "local", "expr": "local", "type": "Ball", "value": "{pos = {x = 10, y = 20}, speed = 1.5}", "arg": false, "expand": true},
      {"name": "r", "expr": "r", "type": "int", "value": "{{r}}", "arg": false, "expand": false}]}
    """;

    private const string LocalView = """
    {"expr": "local", "type": "Ball", "value": "{...}", "expand": true, "addr": 6290992, "size": 16,
     "block": {"addr": 6290992, "hex": "0a000000140000000000c03f00000000"},
     "children": [
       {"name": "pos", "expr": "(local).pos", "type": "Point", "value": "{...}", "expand": true, "addr": 6290992, "size": 8, "offset": 0},
       {"name": "speed", "expr": "(local).speed", "type": "float", "value": "1.5", "expand": false, "addr": 6291000, "size": 4, "offset": 8}],
     "total": 2, "more": false}
    """;

    private static (VariablesPanel Panel, List<string> Calls) FakeVariables(Func<string> frame)
    {
        var calls = new List<string>();
        var p = new VariablesPanel(() => (cmd, args) =>
        {
            string expr = args?.GetType().GetProperty("expr")?.GetValue(args) as string ?? "";
            calls.Add(cmd + (expr != "" ? " " + expr : ""));
            return Task.FromResult(JsonNode.Parse(cmd == "variables" ? frame() : LocalView));
        }) { Size = new Size(900, 400) };
        return (p, calls);
    }

    private static string[] Names(VariablesPanel p) => p.Grid.Rows.Select(r => r.Cells[0]).ToArray();

    private static void TestVariablesPanelOpensAndRemembers()
    {
        int r = 5;
        string function = "main";
        var (p, calls) = FakeVariables(() => FrameVariables(function, r));
        p.Load(1).GetAwaiter().GetResult();
        Eq("#1 main · v.c:17", p.HeaderText, "cabeçalho");
        Eq("  argc|▶ local|  r", string.Join("|", Names(p)), "linhas");
        if (p.Grid.Rows[0].CellFore?[0] != Theme.Acc2) throw new Exception("argumento devia ter a cor dos argumentos");
        p.Toggle(p.Roots[1]).GetAwaiter().GetResult();
        Eq("  argc|▼ local|  ▶ pos|    speed|  r", string.Join("|", Names(p)), "local aberto");
        Eq("Point", p.Grid.Rows[2].Cells[1], "tipo do filho");
        if (p.Grid.SelectedRow?.Tag != p.Roots[1]) throw new Exception("a seleção devia ficar no nó aberto");

        // proxima parada na mesma funcao: local reabre sozinho e r (que mudou) fica em destaque
        r = 6;
        calls.Clear();
        p.Load(1).GetAwaiter().GetResult();
        Eq("variables|variable local", string.Join("|", calls), "pedidos ao reabrir");
        Eq("  argc|▼ local|  ▶ pos|    speed|  r", string.Join("|", Names(p)), "reaberto");
        var rRow = p.Grid.Rows[^1];
        if (rRow.CellFore?[2] != Theme.Acc) throw new Exception("valor que mudou devia ficar em destaque");
        if (p.Grid.Rows[0].CellFore?[2] != null) throw new Exception("valor igual não devia ter destaque");

        // outra funcao: nada aberto, nada em destaque; voltar a main reabre o que estava aberto
        function = "step";
        p.Load(0).GetAwaiter().GetResult();
        Eq("  argc|▶ local|  r", string.Join("|", Names(p)), "outra função começa fechada");
        if (p.Grid.Rows.Any(x => x.CellFore?[2] == Theme.Acc)) throw new Exception("outra função não tem destaque");
        function = "main";
        p.Load(1).GetAwaiter().GetResult();
        Eq("  argc|▼ local|  ▶ pos|    speed|  r", string.Join("|", Names(p)), "main lembrada");

        // fechar e a parada seguinte nao reabre
        p.Toggle(p.Roots[1]).GetAwaiter().GetResult();
        p.Load(1).GetAwaiter().GetResult();
        Eq("  argc|▶ local|  r", string.Join("|", Names(p)), "fechado continua fechado");

        p.Clear(VariablesPanel.IdleText);
        if (p.Grid.Rows.Count != 0 || p.HeaderText != VariablesPanel.IdleText) throw new Exception("Clear");
    }

    private static void TestVariablesPanelShowsServerError()
    {
        var p = new VariablesPanel(() => (_, _) => throw new BackendException("o programa nao esta parado", null)) { Size = new Size(900, 400) };
        p.Load(0).GetAwaiter().GetResult();
        Eq("o programa nao esta parado", p.HeaderText, "erro no cabeçalho");
        if (p.Grid.Rows.Count != 0) throw new Exception("sem linhas no erro");
        if (VariablesPanel.Tip.Contains("Brick") || !VariablesPanel.Tip.Contains("memória")) throw new Exception("dica: " + VariablesPanel.Tip);
    }

    private static void TestTypedMemoryLines()
    {
        var lines = VariablesPanel.TypedMemoryLines((JsonObject)JsonNode.Parse(LocalView)!);
        Eq("local: Ball @ 0x0000005ffe30, 16 bytes", lines[0], "cabeçalho");
        Eq("  bloco: 0x0000005ffe30, 16 bytes", lines[1], "bloco próprio");
        if (!lines.Any(l => l.Contains("+8") && l.Contains("speed") && l.Contains("float") && l.EndsWith("1.5")))
            throw new Exception("campo speed: " + string.Join(" / ", lines));
        var pointer = (JsonObject)JsonNode.Parse("""
        {"expr": "ball", "type": "Ball *", "value": "0x5ffe30", "expand": true, "addr": 6290944, "size": 8,
         "block": {"addr": 6290992, "hex": "0a000000"}, "children": [], "total": 6, "more": true}
        """)!;
        lines = VariablesPanel.TypedMemoryLines(pointer);
        Eq("  valor: 0x5ffe30", lines[1], "valor do ponteiro");
        Eq("  bloco: 0x0000005ffe30, 4 bytes (o objeto apontado)", lines[2], "bloco apontado");
        if (!lines[^1].Contains("6 filhos")) throw new Exception("mais filhos: " + lines[^1]);
    }
}
