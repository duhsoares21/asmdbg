using System.Reflection;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>D1: pagina da documentacao (layout, ancoras, links, copiar codigo) e navegacao da aba Docs
/// com um servidor falso (respostas sincronas).</summary>
internal static partial class Program
{
    private static JsonObject DocPage(string id, int paragraphs = 30) => (JsonObject)JsonNode.Parse($$"""
    {"id": "{{id}}", "library": "nasm", "title": "{{id}} Title", "kind": "section", "blocks": [
      {"t": "h", "level": 1, "id": "top", "spans": [{"x": "5.6 ", "f": ""}, {"x": "%macro", "f": "c"}]},
      {"t": "p", "spans": [{"x": "See ", "f": ""}, {"x": "section 8.1", "f": "", "l": "nasm/8.1"}, {"x": " and ", "f": ""}, {"x": "below", "f": "", "l": "#sub"}, {"x": ".", "f": ""}]},
      {"t": "list", "ordered": false, "items": [[{"t": "p", "spans": [{"x": "one", "f": ""}]}], [{"t": "p", "spans": [{"x": "two", "f": "i"}]}]]},
      {"t": "code", "lang": "nasm", "text": "%macro prologue 1\n        push    ebp\n%endmacro"},
      {"t": "table", "header": true, "rows": [[[{"x": "A", "f": ""}], [{"x": "B", "f": ""}]], [[{"x": "1", "f": ""}], [{"x": "x", "f": "c"}]]]}
    ]}
    """)!.AsObject().Also(p =>
    {
        var blocks = (JsonArray)p["blocks"]!;
        for (int i = 0; i < paragraphs; i++)
            blocks.Add(new JsonObject { ["t"] = "p", ["spans"] = new JsonArray { new JsonObject { ["x"] = "Filler paragraph number " + i + " with enough words to wrap around the column at least once or twice in a narrow view.", ["f"] = "" } } });
        blocks.Add(JsonNode.Parse("""{"t": "h", "level": 2, "id": "sub", "spans": [{"x": "5.6.1 Sub", "f": ""}]}"""));
        blocks.Add(JsonNode.Parse("""{"t": "p", "spans": [{"x": "end", "f": ""}]}"""));
    });

    private static T Also<T>(this T x, Action<T> a) { a(x); return x; }

    private static void TestDocPageLayout()
    {
        var v = new DocPageView { Size = new Size(700, 400) };
        v.SetPage(DocPage("nasm/5.6"));
        if (!v.Anchors.Contains("top") || !v.Anchors.Contains("sub")) throw new Exception("ancoras: " + string.Join(",", v.Anchors));
        if (v.AnchorY("sub") <= v.AnchorY("top") + 400) throw new Exception($"ancora sub devia estar bem abaixo: {v.AnchorY("sub")}");
        if (v.ContentHeight <= 400) throw new Exception("pagina longa devia rolar");
        var links = v.Links;
        if (!links.Contains("nasm/8.1") || !links.Contains("#sub")) throw new Exception("links: " + string.Join(",", links));
        if (v.CodeBlockCount != 1) throw new Exception("blocos de codigo: " + v.CodeBlockCount);
        Eq("%macro prologue 1" + Environment.NewLine + "        push    ebp" + Environment.NewLine + "%endmacro", v.CodeBlockText(0), "texto do bloco de codigo");
        var pt = v.LinkPoint("nasm/8.1") ?? throw new Exception("sem ponto do link");
        Eq("nasm/8.1", v.LinkAt(pt) ?? "", "link no ponto");
        if (v.LinkAt(new Point(2, 2)) != null) throw new Exception("margem nao e link");
        if (!v.PlainText.Contains("Filler paragraph number 29")) throw new Exception("texto da pagina incompleto");
        // largura menor: mais linhas
        int h1 = v.ContentHeight;
        v.Size = new Size(380, 400);
        if (v.ContentHeight <= h1) throw new Exception("estreitar devia quebrar mais linhas");
        // rolar ate a ancora e clicar no link depois da rolagem
        if (!v.ScrollToAnchor("sub") || v.Scroll <= 0) throw new Exception("ScrollToAnchor nao rolou");
        string? clicked = null;
        v.LinkClicked += l => clicked = l;
        v.ScrollToAnchor("top");
        var p2 = v.LinkPoint("#sub")!.Value;
        typeof(Control).GetMethod("OnMouseDown", BindingFlags.NonPublic | BindingFlags.Instance)!
            .Invoke(v, [new MouseEventArgs(MouseButtons.Left, 1, p2.X, p2.Y, 0)]);
        Eq("#sub", clicked ?? "", "clique no link");
        // pinta sem erro (tamanho pequeno e grande)
        using var bmp = new Bitmap(380, 400);
        using var g = Graphics.FromImage(bmp);
        typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!
            .Invoke(v, [new PaintEventArgs(g, new Rectangle(0, 0, 380, 400))]);
    }

    private sealed class FakeDocs
    {
        public readonly List<string> Calls = [];
        public bool Installed = true;

        public Task<JsonNode?> Call(string cmd, object? args)
        {
            var a = args == null ? new JsonObject() : JsonNode.Parse(System.Text.Json.JsonSerializer.Serialize(args))!.AsObject();
            Calls.Add(cmd + " " + a.ToJsonString());
            JsonNode? r = cmd switch
            {
                "docs_status" => new JsonObject { ["installed"] = Installed, ["path"] = "C:/x/docs.sqlite" },
                "docs_page" => DocPage(a["id"]!.GetValue<string>(), 10),
                "docs_search" => JsonNode.Parse("""{"results": [{"id": "nasm/5.6", "anchor": "", "title": "5.6 Multi-Line Macros", "section": "", "library": "nasm"}, {"id": "nasm/5.6", "anchor": "sub", "title": "5.6 Multi-Line Macros", "section": "5.6.1 Sub", "library": "nasm"}]}"""),
                "docs_lookup" => a["word"]!.GetValue<string>() == "macro" ? new JsonObject { ["hit"] = null }
                    : JsonNode.Parse("""{"hit": {"id": "nasm/8.1", "anchor": "", "title": "8.1 BITS"}}"""),
                _ => throw new Exception("comando inesperado " + cmd),
            };
            return Task.FromResult(r);
        }
    }

    private static void Run(Task t) => t.GetAwaiter().GetResult();

    private static void TestDocsNavigationHistory()
    {
        var fake = new FakeDocs();
        var panel = new DocsPanel(() => fake.Call) { Size = new Size(1000, 600) };
        Run(panel.Navigate("nasm/5.6"));
        Run(panel.Navigate("#sub"));
        Eq("nasm/5.6", panel.CurrentId, "ancora na mesma pagina");
        Eq("sub", panel.CurrentAnchor, "ancora atual");
        if (fake.Calls.Count(c => c.StartsWith("docs_page")) != 1) throw new Exception("ancora na mesma pagina nao deve recarregar: " + string.Join(" | ", fake.Calls));
        Run(panel.Navigate("nasm/8.1"));
        Eq("nasm/8.1", panel.View.PageId, "pagina nova");
        Run(panel.Back());
        Eq("nasm/5.6", panel.View.PageId, "voltar");
        Eq("sub", panel.CurrentAnchor, "voltar restaura a ancora");
        if (!panel.CanGoForward) throw new Exception("devia poder avancar");
        Run(panel.Forward());
        Eq("nasm/8.1", panel.View.PageId, "avancar");
        Run(panel.Back());
        Run(panel.Navigate("nasm/9.7"));
        if (panel.CanGoForward) throw new Exception("navegar depois de voltar corta o avancar");
        Run(panel.Back());
        Eq("nasm/5.6", panel.View.PageId, "historico sem a pagina cortada");
        Run(panel.Navigate("news:comp.lang.asm"));   // ignorado
        Eq("nasm/5.6", panel.View.PageId, "link news: nao navega");
    }

    private static void TestDocsSearchAndLookup()
    {
        var fake = new FakeDocs();
        var panel = new DocsPanel(() => fake.Call) { Size = new Size(1000, 600) };
        Run(panel.Search("%mac"));
        Eq("2", panel.Results.Rows.Count.ToString(), "resultados");
        Eq("5.6.1 Sub", panel.Results.Rows[1].Cells[0], "resultado com ancora mostra a secao");
        Run(panel.Lookup("bits", "nasm"));
        Eq("nasm/8.1", panel.View.PageId, "F1 com termo exato");
        Eq("bits", panel.Query, "F1 preenche a busca");
        Run(panel.Lookup("macro", "nasm"));    // sem hit: abre o primeiro resultado da busca
        Eq("nasm/5.6", panel.View.PageId, "F1 sem termo exato abre o primeiro resultado");
        fake.Installed = false;
        var p2 = new DocsPanel(() => fake.Call) { Size = new Size(1000, 600) };
        Run(p2.Lookup("bits", "nasm"));
        if (!p2.View.PlainText.Contains("asmdbg docs build")) throw new Exception("sem indice devia mostrar como instalar");
        if (fake.Calls.Count(c => c.StartsWith("docs_lookup")) != 2 || !fake.Calls[^1].StartsWith("docs_status")) throw new Exception("sem indice nao chama lookup: " + string.Join(" | ", fake.Calls));
    }

    private static void TestWordAtCaretForF1()
    {
        var v = View("    %macro foo 1\n    mov rax, [rel x]\n");
        K(v, Keys.Right, 6);
        Eq("%macro", v.WordAtCaret() ?? "", "palavra com %");
        K(v, Keys.Down);
        K(v, Keys.Home);
        K(v, Keys.Right);
        Eq("mov", v.WordAtCaret() ?? "", "instrucao");
        K(v, Keys.End);
        if (v.WordAtCaret() != null) throw new Exception("fim da linha depois de ']' nao e palavra");
    }

    private static void TestDocListLabels()
    {
        var page = (JsonObject)JsonNode.Parse("""
        {"id": "c/x", "title": "x", "blocks": [
          {"t": "list", "ordered": false, "labels": ["1)", "5-8)"], "items": [
            [{"t": "p", "spans": [{"x": "first", "f": ""}]}],
            [{"t": "p", "spans": [{"x": "second\nline", "f": ""}]}]]},
          {"t": "list", "ordered": false, "labels": [""], "items": [[{"t": "p", "spans": [{"x": "indented", "f": ""}]}]]}
        ]}
        """)!;
        var v = new DocPageView { Size = new Size(600, 400) };
        v.SetPage(page);
        string t = v.PlainText;
        if (!t.Contains("1) first") || !t.Contains("5-8) second")) throw new Exception("rotulos da lista: " + t);
        if (t.Contains("- indented") || !t.Contains("indented")) throw new Exception("rotulo vazio = so recuo: " + t);
        using var bmp = new Bitmap(600, 400);
        using var g = Graphics.FromImage(bmp);
        typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!
            .Invoke(v, [new PaintEventArgs(g, new Rectangle(0, 0, 600, 400))]);
    }

    private static void TestWordAtCaretC()
    {
        var v = View("#include <stdio.h>\n  #  define X 1\nint main(void) { printf(\"x\"); }\n", "t.c");
        K(v, Keys.Right, 3);
        Eq("#include", v.WordAtCaret() ?? "", "#include em C");
        K(v, Keys.Down);
        K(v, Keys.End);
        K(v, Keys.Left, 5);
        Eq("#define", v.WordAtCaret() ?? "", "# separado da diretiva");
        K(v, Keys.Down);
        K(v, Keys.Home);
        K(v, Keys.Right, 18);
        Eq("printf", v.WordAtCaret() ?? "", "funcao");
        var a = View("x: dd 1 # nada\n");
        K(a, Keys.End);
        K(a, Keys.Left, 2);
        Eq("nada", a.WordAtCaret() ?? "", "em asm o # nao entra");
        var m = View("b.pos = p->x;\n", "t.c");
        K(m, Keys.Right, 3);
        Eq("pos", m.WordAtCaret() ?? "", "membro depois de '.' em C (C10c)");
        K(m, Keys.Home);
        Eq("b", m.WordAtCaret() ?? "", "variavel antes de '.' em C");
        var l = View("  jmp .loop\n");
        K(l, Keys.End);
        Eq(".loop", l.WordAtCaret() ?? "", "label local do asm continua com o ponto");
    }

    private static JsonObject ExamplePage(string id, bool withNasm = true)
    {
        var variants = new JsonArray { new JsonObject { ["lang"] = "c", ["text"] = "bool result = F(a);" } };
        if (withNasm) variants.Add(new JsonObject { ["lang"] = "nasm", ["text"] = "default rel\nextern F\n\nsection .text\n    call F wrt ..plt" });
        var ex = new JsonObject { ["t"] = "example", ["official"] = false, ["variants"] = variants };
        if (!withNasm) ex["missing"] = new JsonObject { ["nasm"] = "inline" };
        else ex["notes"] = new JsonObject { ["nasm"] = new JsonArray { new JsonArray {
            new JsonObject { ["x"] = "wrt ..plt", ["f"] = "c" },
            new JsonObject { ["x"] = " is optional with -no-pie. See ", ["f"] = "" },
            new JsonObject { ["x"] = "9.10.3", ["f"] = "", ["l"] = "nasm/9.10#section-9.10.3" } } } };
        return new JsonObject
        {
            ["id"] = id, ["title"] = id,
            ["blocks"] = new JsonArray { new JsonObject { ["t"] = "h", ["level"] = 1, ["id"] = "", ["spans"] = new JsonArray { new JsonObject { ["x"] = id, ["f"] = "" } } }, ex },
        };
    }

    private static void TestExampleSelectorIsGlobal()
    {
        Theme.DocsExampleLang = "c";
        var a = new DocPageView { Size = new Size(700, 400) };
        var b = new DocPageView { Size = new Size(700, 400) };
        a.SetPage(ExamplePage("p1"));
        b.SetPage(ExamplePage("p2", withNasm: false));
        Eq("c", a.CodeBlockLang(0), "comeca em C");
        if (a.PlainText.Contains("Note:") || a.Links.Contains("nasm/9.10#section-9.10.3")) throw new Exception("nota NASM nao aparece em C");
        int hC = a.ContentHeight;
        Eq("bool result = F(a);", a.CodeBlockText(0), "texto C");
        var pt = a.ExampleTabPoint("nasm") ?? throw new Exception("sem aba NASM");
        typeof(Control).GetMethod("OnMouseDown", BindingFlags.NonPublic | BindingFlags.Instance)!
            .Invoke(a, [new MouseEventArgs(MouseButtons.Left, 1, pt.X, pt.Y, 0)]);
        Eq("nasm", Theme.DocsExampleLang, "clique na aba muda o seletor global");
        Eq("nasm", a.CodeBlockLang(0), "pagina atual troca");
        if (!a.CodeBlockText(0).Contains("call F wrt ..plt")) throw new Exception("texto NASM: " + a.CodeBlockText(0));
        if (!a.PlainText.Contains("Note: wrt ..plt is optional with -no-pie")) throw new Exception("nota da variante NASM: " + a.PlainText);
        if (!a.Links.Contains("nasm/9.10#section-9.10.3")) throw new Exception("link da nota");
        if (a.ContentHeight <= hC) throw new Exception("a nota entra na altura da caixa");
        Eq("c", b.CodeBlockLang(0), "sem variante NASM mostra C");
        if (b.CodeBlockNote(0)?.Contains("inline") != true) throw new Exception("nota da variante ausente: " + b.CodeBlockNote(0));
        var c = new DocPageView { Size = new Size(700, 400) };
        c.SetPage(ExamplePage("p3"));
        Eq("nasm", c.CodeBlockLang(0), "paginas seguintes abrem na escolha");
        if (!c.PlainText.Contains("wrt ..plt")) throw new Exception("PlainText usa a variante escolhida");
        Theme.DocsExampleLang = "c";
        Eq("c", c.CodeBlockLang(0), "voltar para C");
        string path = Environment.GetEnvironmentVariable("ASMDBG_UI_SETTINGS")!;
        if (!File.ReadAllText(path).Contains("\"DocsExampleLang\":\"c\"")) throw new Exception("escolha salva no arquivo de preferencias");
        using var bmp = new Bitmap(700, 400);
        using var g = Graphics.FromImage(bmp);
        typeof(Control).GetMethod("OnPaint", BindingFlags.NonPublic | BindingFlags.Instance)!
            .Invoke(b, [new PaintEventArgs(g, new Rectangle(0, 0, 700, 400))]);
    }
}
