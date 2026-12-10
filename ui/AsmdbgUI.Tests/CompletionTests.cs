using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>E5: lista de autocompletar e dica de assinatura com um servidor falso (respostas sincronas).</summary>
internal static partial class Program
{
    private static (CodeView View, CompletionController Ctl, List<string> Calls) CompletionView(string text, string path = "t.asm")
    {
        var v = View(text, path);
        var calls = new List<string>();
        CompletionController.CallFn fake = (cmd, args) =>
        {
            string a = System.Text.Json.JsonSerializer.Serialize(args);
            calls.Add(cmd + " " + a);
            if (cmd == "completions")
            {
                var o = JsonNode.Parse(a)!.AsObject();
                string t = o["text"]!.GetValue<string>()[..o["col"]!.GetValue<int>()];
                string prefix = System.Text.RegularExpressions.Regex.Match(t, @"[\w.$@?%#]*$").Value;
                var all = new[] { ("mov", "instruction"), ("movzx", "instruction"), ("movsx", "instruction"), ("SALVA", "macro"),
                                  ("Update", "label"), ("SDL_Init", "lib"), ("SDL_Quit", "lib") };
                var items = new JsonArray(all.Where(x => x.Item1.StartsWith(prefix, StringComparison.OrdinalIgnoreCase))
                    .Select(x => (JsonNode)new JsonObject { ["label"] = x.Item1, ["insert"] = x.Item1, ["kind"] = x.Item2, ["detail"] = "" }).ToArray());
                return Task.FromResult<JsonNode?>(new JsonObject { ["prefix"] = prefix, ["items"] = items, ["context"] = "x" });
            }
            if (cmd == "signature")
                return Task.FromResult<JsonNode?>(JsonNode.Parse("""
                    {"signature": "bool SDL_Init(SDL_InitFlags flags);", "params": ["SDL_InitFlags flags"], "registers": ["rcx"],
                     "abi": "win64", "notes": ["Win64: 32 bytes de shadow space"], "source": "sdl3"}
                    """));
            return Task.FromResult<JsonNode?>(new JsonObject());
        };
        var ctl = new CompletionController(v, () => fake) { DelayMs = 0 };
        return (v, ctl, calls);
    }

    private static void TestCompletionTypingAndAccept()
    {
        var (v, ctl, calls) = CompletionView("\n");
        Type(v, "    m");
        if (ctl.IsOpen || calls.Count != 0) throw new Exception("1 letra nao abre");
        Type(v, "o");
        if (!ctl.IsOpen || ctl.Popup.Items.Count != 3 || ctl.Popup.Selected?.Label != "mov") throw new Exception("lista: " + string.Join(",", ctl.Popup.Items.Select(i => i.Label)));
        Type(v, "vz");                                   // filtra local, sem novo pedido
        if (calls.Count != 1 || ctl.Popup.Items.Count != 1) throw new Exception("filtro local: " + calls.Count);
        K(v, Keys.Tab);
        Eq("    movzx\n", v.SourceText, "Tab aceita");
        if (ctl.IsOpen) throw new Exception("fecha ao aceitar");
        Type(v, " ");
        if (ctl.IsOpen) throw new Exception("espaco fecha");
    }

    private static void TestCompletionKeysAndEscape()
    {
        var (v, ctl, _) = CompletionView("\nfim\n");
        Type(v, "    mo");
        K(v, Keys.Down);
        if (ctl.Popup.Selected?.Label != "movzx") throw new Exception("Down");
        K(v, Keys.Up);
        K(v, Keys.Up);
        if (ctl.Popup.Selected?.Label != "mov") throw new Exception("Up no topo");
        K(v, Keys.Escape);
        if (ctl.IsOpen) throw new Exception("Esc fecha");
        Eq("    mo\nfim\n", v.SourceText, "Esc nao muda o texto");
        K(v, Keys.Control | Keys.Space);                 // pede de novo na hora
        if (!ctl.IsOpen) throw new Exception("Ctrl+Espaco abre");
        K(v, Keys.Down);
        K(v, Keys.Enter);
        Eq("    movzx\nfim\n", v.SourceText, "Enter aceita o selecionado (sem quebrar linha)");
        K(v, Keys.Down);
        if (v.CaretLine != 2) throw new Exception($"com a lista fechada as setas voltam ao editor (linha {v.CaretLine}, aberta {ctl.IsOpen}, texto {Show(v.SourceText)})");
    }

    private static void TestCompletionCallSignature()
    {
        var (v, ctl, calls) = CompletionView("\n");
        Type(v, "    call SDL_I");
        if (!ctl.IsOpen || ctl.Popup.Selected?.Label != "SDL_Init") throw new Exception("call");
        K(v, Keys.Enter);
        Eq("    call SDL_Init\n", v.SourceText, "aceitar o alvo do call");
        if (!ctl.Tip.Visible || ctl.Tip.Args.Count != 1 || ctl.Tip.Args[0].Reg != "rcx") throw new Exception("assinatura com registrador");
        if (!calls.Last().StartsWith("signature") || !calls.Last().Contains("SDL_Init")) throw new Exception("pedido: " + calls.Last());
        K(v, Keys.Escape);
        if (ctl.Tip.Visible) throw new Exception("Esc fecha a dica");
    }

    private static void TestCompletionCSignatureArgs()
    {
        var (v, ctl, _) = CompletionView("\n", "t.c");
        Type(v, "x = SDL_Init(");
        if (!ctl.Tip.Visible || ctl.Tip.Current != 0) throw new Exception("( abre a dica");
        Type(v, "a, ");
        if (ctl.Tip.Current != 1) throw new Exception("virgula avanca: " + ctl.Tip.Current);
        Type(v, ")");
        if (ctl.Tip.Visible) throw new Exception(") fecha");
    }
}
