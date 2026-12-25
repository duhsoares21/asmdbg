using System.Text.Json.Nodes;
using System.Text.RegularExpressions;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Language server de mentira ("AsmdbgUI.Tests.exe --fake-lsp"): fala LSP pela entrada e saida padrao, com
/// respostas tiradas do texto que recebeu. Com `pull`, so da os erros quando perguntado; com `lint`, acha LINT em vez de ERRO, AVISO e DICA.</summary>
internal static class FakeLanguageServer
{
    public static int Run(bool pull, bool lint)
    {
        var docs = new Dictionary<string, string>();
        var versions = new Dictionary<string, int>();
        var done = new ManualResetEventSlim();
        int exit = 1;
        bool shutdown = false;
        var rpc = new JsonRpc(Console.OpenStandardInput(), Console.OpenStandardOutput());

        static JsonObject RangeOf(string text, int index, int length)
        {
            string before = text[..index].Replace("\r\n", "\n");
            int line = before.Count(c => c == '\n'), col = index - (text.LastIndexOf('\n', Math.Max(0, index - 1)) is var n && index > 0 ? n + 1 : 0);
            return new JsonObject { ["start"] = Lsp.Position(line, col), ["end"] = Lsp.Position(line, col + length) };
        }

        (string Uri, string Text, int Line, int Col) At(JsonNode? p)
        {
            string uri = p!["textDocument"]!["uri"]!.GetValue<string>();
            return (uri, docs[uri], p["position"]!["line"]!.GetValue<int>(), p["position"]!["character"]!.GetValue<int>());
        }

        static string WordAt(string text, int line, int col)
        {
            string l = text.Replace("\r\n", "\n").Split('\n')[line];
            return Regex.Matches(l, @"\w+").FirstOrDefault(m => m.Index <= col && col <= m.Index + m.Length)?.Value ?? "";
        }

        JsonArray Problems(string text)
        {
            var list = Regex.Matches(text, lint ? "LINT" : "ERRO|AVISO|DICA").Select(m => (JsonNode)new JsonObject
            {
                ["range"] = RangeOf(text, m.Index, m.Length), ["severity"] = m.Value == "ERRO" ? 1 : m.Value is "AVISO" or "LINT" ? 2 : 4,
                ["message"] = "achei " + m.Value, ["source"] = "falso", ["code"] = lint ? "sem-lint" : 7,
                ["codeDescription"] = new JsonObject { ["href"] = "https://exemplo.com/regra" }, ["data"] = "do server",
            }).ToArray();
            return new JsonArray(list);
        }

        void Publish(string uri)
        {
            if (pull) return;
            // como o pyright: dois-pontos escapados e letra minuscula
            string odd = Regex.Replace(uri, "^file:///([A-Z]):", m => $"file:///{m.Groups[1].Value.ToLowerInvariant()}%3A");
            rpc.Notify("textDocument/publishDiagnostics", new JsonObject { ["uri"] = odd, ["diagnostics"] = Problems(docs[uri]), ["version"] = versions.GetValueOrDefault(uri) });
        }

        static JsonObject Edit(JsonNode? range, string text) => new() { ["range"] = range!.DeepClone(), ["newText"] = text };

        // ERRO: edicao que so vem no resolve, com versao; AVISO: comando que pede a edicao; LINT: mexe em todos os arquivos abertos
        JsonArray Actions(JsonNode? p)
        {
            string uri = p!["textDocument"]!["uri"]!.GetValue<string>();
            var list = new JsonArray();
            foreach (var d in p["context"]!["diagnostics"]!.AsArray())
            {
                if (d!["data"]?.GetValue<string>() != "do server") continue;
                string word = d["message"]!.GetValue<string>()["achei ".Length..];
                if (word == "ERRO")
                {
                    list.Add(new JsonObject { ["title"] = "refatorar", ["kind"] = "refactor.extract", ["edit"] = new JsonObject() });
                    list.Add(new JsonObject { ["title"] = "impossivel", ["kind"] = "quickfix", ["disabled"] = new JsonObject { ["reason"] = "x" } });
                    list.Add(new JsonObject { ["title"] = "apagar arquivo", ["kind"] = "quickfix", ["edit"] = new JsonObject { ["documentChanges"] = new JsonArray(new JsonObject { ["kind"] = "delete", ["uri"] = uri }) } });
                    list.Add(new JsonObject { ["title"] = "tirar ERRO", ["kind"] = "quickfix", ["isPreferred"] = true, ["data"] = new JsonObject { ["uri"] = uri, ["range"] = d["range"]!.DeepClone() } });
                }
                else if (word == "AVISO")
                    list.Add(new JsonObject { ["title"] = "trocar AVISO & sair", ["command"] = "falso.trocar", ["arguments"] = new JsonArray(uri, d["range"]!.DeepClone()) });
                else
                    list.Add(new JsonObject { ["title"] = "tirar LINT", ["kind"] = "quickfix", ["edit"] = new JsonObject { ["changes"] = new JsonObject(docs
                        .Select(f => KeyValuePair.Create(f.Key, (JsonNode?)new JsonArray(Problems(f.Value).Select(x => (JsonNode)Edit(x!["range"], "limpo")).ToArray())))) } });
            }
            return list;
        }

        async Task<JsonNode?> Swap(JsonNode? p)
        {
            var args = p!["arguments"]!.AsArray();
            var answer = await rpc.Request("workspace/applyEdit", new JsonObject { ["edit"] = new JsonObject { ["changes"] = new JsonObject { [args[0]!.GetValue<string>()] = new JsonArray(Edit(args[1], "trocado")) } } });
            if (answer?["applied"]?.GetValue<bool>() != true) throw new Exception("recusado");
            return null;
        }

        JsonArray Find(string pattern) => new(docs.SelectMany(d => Regex.Matches(d.Value, pattern)
            .Select(m => (JsonNode)new JsonObject { ["uri"] = d.Key, ["range"] = RangeOf(d.Value, m.Groups["n"].Index, m.Groups["n"].Length) })).ToArray());

        JsonNode? Complete(JsonNode? p)
        {
            var (_, text, line, col) = At(p);
            string before = text.Replace("\r\n", "\n").Split('\n')[line][..col];
            int start = col - Regex.Match(before, @"\w*$").Length;
            JsonObject Item(string label, string sort, JsonObject? more = null)
            {
                var o = new JsonObject { ["label"] = label, ["kind"] = 3, ["sortText"] = sort };
                foreach (var (k, v) in more ?? []) o[k] = v?.DeepClone();
                return o;
            }
            var edit = new JsonObject { ["range"] = new JsonObject { ["start"] = Lsp.Position(line, start), ["end"] = Lsp.Position(line, col) }, ["newText"] = "importado" };
            return new JsonObject
            {
                ["isIncomplete"] = before.Contains("parcial"),
                ["items"] = before.EndsWith('.') ? new JsonArray(Item("campo", "a"))
                    : new JsonArray(Item("print", "b", new JsonObject { ["detail"] = "(x) -> None" }), Item("printar", "a"), Item(" Impar", "c", new JsonObject { ["filterText"] = "Impar", ["insertText"] = "Impar" }),
                        Item("importado", "d", new JsonObject { ["textEdit"] = edit }), Item($"parcial_{docs.Count}", "e")),
            };
        }

        rpc.AskedLater = (method, p) => method == "workspace/executeCommand" ? Swap(p) : null;
        rpc.Asked = (method, p) =>
        {
            switch (method)
            {
                case "initialize":
                    var hello = JsonNode.Parse("""
                        {"capabilities": {"completionProvider": {"triggerCharacters": ["."], "resolveProvider": true}, "hoverProvider": true, "definitionProvider": true,
                         "referencesProvider": {}, "signatureHelpProvider": {"triggerCharacters": ["(", ","]}, "textDocumentSync": 1, "codeActionProvider": {"resolveProvider": true}, "executeCommandProvider": {"commands": ["falso.trocar"]}}}
                        """)!;
                    if (pull) hello["capabilities"]!["diagnosticProvider"] = new JsonObject { ["interFileDependencies"] = true };
                    return hello;
                case "textDocument/diagnostic": return new JsonObject { ["kind"] = "full", ["items"] = Problems(docs[p!["textDocument"]!["uri"]!.GetValue<string>()]) };
                case "shutdown": shutdown = true; return null;
                case "textDocument/codeAction": return Actions(p);
                case "codeAction/resolve":
                    var action = (JsonObject)p!.DeepClone();
                    string target = action["data"]!["uri"]!.GetValue<string>();
                    action["edit"] = new JsonObject { ["documentChanges"] = new JsonArray(new JsonObject
                    {
                        ["textDocument"] = new JsonObject { ["uri"] = target, ["version"] = versions[target] }, ["edits"] = new JsonArray(Edit(action["data"]!["range"], "certo")),
                    }) };
                    return action;
                case "textDocument/completion": return Complete(p);
                case "completionItem/resolve":
                    var item = (JsonObject)p!.DeepClone();
                    if (item["label"]!.GetValue<string>() == "importado")
                        item["additionalTextEdits"] = new JsonArray(new JsonObject { ["range"] = new JsonObject { ["start"] = Lsp.Position(0, 0), ["end"] = Lsp.Position(0, 0) }, ["newText"] = "import x\n" });
                    return item;
                case "textDocument/hover":
                    var (_, text, line, col) = At(p);
                    return new JsonObject { ["contents"] = new JsonObject { ["kind"] = "markdown", ["value"] = $"```python\n{WordAt(text, line, col)}\n```\n---\n**doc** de `{WordAt(text, line, col)}`" } };
                case "textDocument/definition":
                    var d = At(p);
                    return Find($@"def (?<n>{WordAt(d.Text, d.Line, d.Col)})\b");
                case "textDocument/references":
                    var r = At(p);
                    return Find($@"\b(?<n>{WordAt(r.Text, r.Line, r.Col)})\b");
                case "textDocument/signatureHelp":
                    var s = At(p);
                    string call = s.Text.Replace("\r\n", "\n").Split('\n')[s.Line][..s.Col];
                    return call.LastIndexOf('(') > call.LastIndexOf(')')
                        ? new JsonObject { ["signatures"] = JsonNode.Parse("""[{"label": "f(a: int, b)", "parameters": [{"label": [2, 8]}, {"label": "b"}]}]"""), ["activeParameter"] = call.Count(c => c == ',') }
                        : null;
            }
            throw new RpcException(RpcException.MethodNotFound, method);
        };
        rpc.Notified += (method, p) =>
        {
            string uri = p?["textDocument"]?["uri"]?.GetValue<string>() ?? "";
            if (p?["textDocument"]?["version"] is JsonNode version) versions[uri] = version.GetValue<int>();
            if (method == "initialized")
                _ = Task.Run(async () =>
                {
                    // o cliente precisa responder a isto, inclusive ao que nao conhece
                    var config = await rpc.Request("workspace/configuration", JsonNode.Parse("""{"items": [{}, {}]}"""));
                    string unknown = "";
                    try { await rpc.Request("nao/existe", new JsonObject()); } catch (RpcException ex) { unknown = ex.Code.ToString(); }
                    rpc.Notify("$/progress", new JsonObject { ["token"] = "t", ["value"] = new JsonObject { ["kind"] = "begin", ["title"] = $"config {config!.AsArray().Count} {unknown}", ["percentage"] = 40 } });
                });
            else if (method == "textDocument/didOpen") { docs[uri] = p!["textDocument"]!["text"]!.GetValue<string>(); Publish(uri); }
            else if (method == "textDocument/didChange") { docs[uri] = p!["contentChanges"]![0]!["text"]!.GetValue<string>(); Publish(uri); }
            else if (method == "textDocument/didSave") rpc.Notify("$/progress", JsonNode.Parse("""{"token": "t", "value": {"kind": "end"}}"""));
            else if (method == "textDocument/didClose") { docs[uri] = ""; Publish(uri); docs.Remove(uri); }
            else if (method == "exit") { exit = shutdown ? 0 : 1; done.Set(); }
            if (docs.Values.Any(t => t.Contains("CAIR"))) { Console.Error.WriteLine("motivo da queda"); Environment.Exit(3); }
        };
        rpc.Closed += done.Set;
        rpc.Start();
        done.Wait();
        return exit;
    }
}
