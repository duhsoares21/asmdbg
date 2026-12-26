using System.IO.Pipes;
using System.Text;
using System.Text.Json.Nodes;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Cliente LSP: protocolo, leitura das respostas, comandos, e o Modo Editor inteiro com o server de mentira.</summary>
internal static partial class Program
{
    private static readonly string FakeServer = $"\"{Environment.ProcessPath}\" --fake-lsp";

    private static void TestLspUris()
    {
        Eq("file:///C:/a%20b/%C3%A7%23%25%2B.c", Lsp.UriOf(@"C:\a b\ç#%+.c"), "uri");
        foreach (string p in new[] { @"C:\a b\ç#%+(1)&[x].c", @"\\srv\pasta\x.py", @"D:\漢\😀.js" }) Eq(p, Lsp.PathOf(Lsp.UriOf(p))!, "ida e volta");
        Eq(@"C:\x\a.py", Lsp.PathOf("file:///c%3A/x/a.py")!, "como o pyright escreve");
        if (Lsp.PathOf("jdt://contents/x") != null || Lsp.PathOf("file:///") != null || Lsp.PathOf(null) != null) throw new Exception("outro esquema");
    }

    private static void TestLspTexts()
    {
        static string Hover(string json) => string.Join("|", Lsp.HoverLines(JsonNode.Parse(json)).Select(l => (l.Code ? "#" : "") + l.Text));
        Eq("#int f(int *a)|soma [x] e *a_b* & <c>", Hover("""{"kind": "markdown", "value": "```c\nint f(int *a)\n```\n\n---\n**soma** [x] e *a\\_b* &amp; `<c>`"}""").Replace("||", "|"), "markdown");
        Eq("**fica**", Hover("""{"kind": "plaintext", "value": "**fica**"}"""), "texto puro");
        Eq("#f()||ver aqui", Hover("""[{"language": "js", "value": "f()"}, "ver [aqui](http://x)"]"""), "MarkedString");
        Eq("", Hover("null"), "nada");
        foreach (var (snippet, plain) in new[] { ("for (${1:i}; ${2|n,m|}) { $0}", "for (i|; n) { }"), ("color: $0;", "color: |;"), (@"a\${b\} $x ${", "a${b} $x ${|"), ("${2:b}${1:a${3:c}}", "bac|"), ("simples", "simples|") })
        {
            var (text, caret) = Lsp.PlainSnippet(snippet);
            Eq(plain, text.Insert(caret ?? text.Length, "|"), snippet);
        }
        Eq("a.py:3:4:2", string.Join(" ", Lsp.Locations(JsonNode.Parse("""[{"targetUri": "file:///C:/a.py", "targetRange": {"start": {"line": 1, "character": 0}, "end": {"line": 9, "character": 0}}, "targetSelectionRange": {"start": {"line": 2, "character": 4}, "end": {"line": 2, "character": 6}}}, null]""")).Select(l => $"{Path.GetFileName(l.Path)}:{l.Line}:{l.Col}:{l.Length}")), "LocationLink");
        Eq("0 1 2 3 -1", string.Join(" ", new[] { "print", "Print", "sprint", "p_r_i", "irp" }.Select(c => LanguageDocument.Match("pri", c))), "filtro");
    }

    /// <summary>Mensagem partida, cabecalho a mais, JSON quebrado, cancelamento e fim da conversa.</summary>
    private static void TestJsonRpcFraming()
    {
        using var toClient = new AnonymousPipeServerStream(PipeDirection.Out);
        using var clientIn = new AnonymousPipeClientStream(PipeDirection.In, toClient.ClientSafePipeHandle);
        using var fromClient = new AnonymousPipeServerStream(PipeDirection.In);
        using var clientOut = new AnonymousPipeClientStream(PipeDirection.Out, fromClient.ClientSafePipeHandle);
        using var rpc = new JsonRpc(clientIn, clientOut);
        var seen = new List<string>();
        bool closed = false;
        rpc.Notified += (m, p) => { lock (seen) seen.Add(m + p?.ToJsonString()); };
        rpc.Closed += () => closed = true;
        rpc.Start();
        void Raw(string body, string extra = "", int chunk = 7)
        {
            byte[] b = Encoding.UTF8.GetBytes(body), all = [.. Encoding.ASCII.GetBytes($"{extra}Content-Length: {b.Length}\r\n\r\n"), .. b];
            foreach (var part in all.Chunk(chunk)) { toClient.Write(part); toClient.Flush(); }
        }
        string Sent()
        {
            var header = new StringBuilder();
            while (!header.ToString().EndsWith("\r\n\r\n")) header.Append((char)fromClient.ReadByte());
            var body = new byte[int.Parse(header.ToString().Split(':')[1])];
            fromClient.ReadExactly(body);
            return Encoding.UTF8.GetString(body);
        }
        var first = rpc.Request("a", new JsonObject { ["t"] = "ação" });
        Eq("""{"jsonrpc":"2.0","id":1,"method":"a","params":{"t":"ação"}}""", Sent(), "pedido");
        using var cancel = new CancellationTokenSource();
        var second = rpc.Request("b", null, cancel.Token);
        Eq("""{"jsonrpc":"2.0","id":2,"method":"b"}""", Sent(), "sem params");
        cancel.Cancel();
        Eq("""{"jsonrpc":"2.0","method":"$/cancelRequest","params":{"id":2}}""", Sent(), "cancelado");
        Raw("{quebrado");
        Raw("""{"jsonrpc":"2.0","method":"n","params":["é"]}""", "Content-Type: x\r\n", 3);
        Raw("""{"jsonrpc":"2.0","id":2,"result":1}""");
        Raw("""{"jsonrpc":"2.0","id":"s","method":"pergunta"}""");
        Eq("""{"jsonrpc":"2.0","id":"s","result":null}""", Sent(), "resposta com id de texto");
        Raw("""{"jsonrpc":"2.0","id":1,"error":{"code":5,"message":"não"}}""");
        try { Pump(first); throw new Exception("faltou o erro"); }
        catch (RpcException ex) { Eq("5 não", $"{ex.Code} {ex.Message}", "erro"); }
        if (!second.IsCanceled) throw new Exception("nao cancelou");
        lock (seen) Eq("""n["é"]""", System.Text.RegularExpressions.Regex.Unescape(string.Join("|", seen)), "avisos");
        var third = rpc.Request("c", null);
        toClient.Dispose();
        PumpUntil(() => closed && third.IsCompleted, "fim da conversa");
        if (!third.IsFaulted) throw new Exception("pedido pendente ficou sem resposta");
    }

    private static void TestApplyEdits()
    {
        var v = View("import a\r\nx = pri\r\n", "a.py");
        v.Select(2, 7, 0);
        if (!v.ApplyEdits([new TextEdit(1, 4, 1, 7, "print"), new TextEdit(0, 0, 0, 0, "import b\n")], main: 0)) throw new Exception("recusou");
        Eq("import b\r\nimport a\r\nx = print|\r\n", Caret(v), "item + import");
        K(v, Keys.Control | Keys.Z);
        Eq("import a\r\nx = pri|\r\n", Caret(v), "um desfazer so");
        v.ApplyEdits([new TextEdit(0, 0, 0, 0, "import b\r\n")]);
        Eq("import b\r\nimport a\r\nx = pri|\r\n", Caret(v), "cursor acompanha");
        v.ApplyEdits([new TextEdit(9, 0, 9, 0, "fim")]);
        Eq("import b\r\nimport a\r\nx = pri\r\nfim", v.SourceText, "depois do fim do arquivo");
        if (v.ApplyEdits([new TextEdit(0, 0, 0, 5, ""), new TextEdit(0, 3, 0, 6, "")])) throw new Exception("aceitou sobrepostas");
    }

    private static void TestServerCommands()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-path {Environment.ProcessId}"), old = Environment.GetEnvironmentVariable("PATH")!;
        try
        {
            Directory.CreateDirectory(root);
            File.WriteAllText(Path.Combine(root, "pyright-langserver"), "script de shell");
            File.WriteAllText(Path.Combine(root, "pyright-langserver.cmd"), "");
            File.WriteAllText(Path.Combine(root, "clangd.exe"), "");
            var c = ServerCatalog.For("a.cpp", Language.ForPath("a.cpp")!)!;
            var python = ServerCatalog.For("a.py", Language.ForPath("a.py")!)!;
            Environment.SetEnvironmentVariable("PATH", root + ";.;" + old);
            Eq("pyright-langserver.cmd --stdio PATH", ServerCatalog.Find(python, null, []) is { } p ? $"{Path.GetFileName(p.File)} {string.Join(' ', p.Args)} {p.Origin}" : "", "PATH");
            string own = Path.Combine(root, "clangd.exe");
            Eq("instalado pelo asmdbg", ServerCatalog.Find(c, null, [new("clangd", "1", 1, "x", own)])?.Origin ?? "", "o baixado vem antes do PATH");
            // um pacote com varios programas: cada linguagem acha o seu ao lado
            foreach (string name in new[] { "vscode-html-language-server.cmd", "vscode-css-language-server.cmd", "tsc.cmd" }) File.WriteAllText(Path.Combine(root, name), "");
            ServerDownload web = new("vscode-langservers", "1", 1, "x", Path.Combine(root, "vscode-html-language-server.cmd")), ts = new("typescript", "7", 1, "x", Path.Combine(root, "tsc.cmd"));
            Eq("vscode-css-language-server.cmd --stdio", Command("a.css", web), "css");
            Eq("", Command("a.json", web), "o json nao veio");
            Eq("tsc.cmd --lsp --stdio", Command("a.ts", ts), "o segundo comando");
            string Command(string file, ServerDownload d) => ServerCatalog.Find(ServerCatalog.For(file, Language.ForPath(file)!)!, null, [d]) is { Origin: "instalado pelo asmdbg" } f ? $"{Path.GetFileName(f.File)} {string.Join(' ', f.Args)}" : "";
            Eq("configurado -x", ServerCatalog.Find(c, new ServerChoice { Command = $"\"{own}\" -x" }, []) is { } x ? $"{x.Origin} {x.Args[0]}" : "", "o configurado vence");
            if (ServerCatalog.Find(c, new ServerChoice { Command = "nao-existe-xyz" }, []) != null) throw new Exception("comando errado nao cai no automatico");
            if (ServerCatalog.Parse(@"sub\clangd.exe", "") != null) throw new Exception("caminho relativo");
        }
        finally { Environment.SetEnvironmentVariable("PATH", old); Directory.Delete(root, true); }
        // toda linguagem do editor aparece na lista uma vez
        var names = ServerCatalog.All.SelectMany(s => s.Languages).ToList();
        Eq(names.Count, names.Distinct().Count(), "repetida");
        foreach (var l in Language.All.Where(l => l != Language.Plain)) if (!names.Contains(l.Name)) throw new Exception("falta " + l.Name);
        foreach (var s in ServerCatalog.All) if (s.Program.Length > 0 && s.Download == null && (s.Site.Length == 0 || s.Install.Length == 0)) throw new Exception(s.Key + ": sem como instalar");
        if (ServerCatalog.For("a.vue", Language.ForPath("a.vue")!) != null) throw new Exception("vue nao e html");
        Eq("typescriptreact cpp dockerfile", string.Join(" ", new[] { "a.tsx", "a.hpp", "Dockerfile" }.Select(f => ServerCatalog.LanguageId(f, Language.ForPath(f)!))), "languageId");
    }

    /// <summary>Dica, autocompletar e assinatura num editor solto (numa janela que nao aparece, nenhum filho fica Visible).</summary>
    private static void TestLanguageServerWhileTyping()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-lsp-{Environment.ProcessId}");
        Directory.CreateDirectory(root);
        Theme.SetServerChoice("python", new ServerChoice { Command = FakeServer });
        using var host = new LanguageServerHost(root, _ => true, _ => { });
        try
        {
            var view = View("x = ERRO + AVISO DICA\r\nsoma(1)\r\n\r\n", Path.Combine(root, "a.py"));
            var doc = host.Attach(view);
            doc.CompletionDelay = 1;
            PumpUntil(() => host.Diagnostics.Any(), "server pronto");
            Pump(doc.ShowHoverAt(0, 5));
            Eq("achei ERRO  (falso 7)\n\nERRO\n\ndoc de ERRO", doc.Hover.Shown, "dica do mouse");
            using (var bmp = new Bitmap(800, 600)) doc.Hover.DrawToBitmap(bmp, doc.Hover.ClientRectangle);
            K(view, Keys.Escape);
            if (doc.Hover.Visible) throw new Exception("Esc nao fecha a dica");

            // autocompletar: ordem, filtro enquanto digita, item que traz um import
            string Shown() => string.Join(" ", doc.Popup.Items.Select(i => i.Label));
            view.Select(3, 0, 0);
            Type(view, "pr");
            PumpUntil(() => doc.Popup.Visible, "lista");
            Eq("printar print Impar importado parcial_1", Shown(), "comeco igual primeiro, depois sortText; no fim, so as letras em ordem");
            Type(view, "int");
            Eq("printar print", Shown(), "filtrou sem pedir");
            K(view, Keys.Down);
            K(view, Keys.Enter);
            Eq("print|", Caret(view).Split("\r\n")[2], "aceitou");
            K(view, Keys.Enter);
            Type(view, "impo");
            PumpUntil(() => doc.Popup.Visible, "lista 2");
            K(view, Keys.Tab);
            PumpUntil(() => view.SourceText.StartsWith("import x\r\n"), "import do resolve");
            Eq("importado|", Caret(view).Split("\r\n")[4], "cursor continua no item");
            K(view, Keys.Enter);
            Type(view, "i");
            PumpUntil(() => doc.Popup.Visible, "uma letra ja pede");
            Type(view, " ");
            if (doc.Popup.Visible) throw new Exception("espaco nao fecha");
            Type(view, "x.");
            PumpUntil(() => doc.Popup.Visible, "ponto");
            Eq("campo", Shown(), "depois do ponto");
            K(view, Keys.Escape);
            K(view, Keys.Back);
            Type(view, "123");
            Application.DoEvents(); Thread.Sleep(60); Application.DoEvents();
            if (doc.Popup.Visible) throw new Exception("numero abriu a lista");

            // assinatura
            Type(view, " f(");
            PumpUntil(() => doc.Signature.Visible, "assinatura");
            Eq("f(a: int, b) a: int 0", $"{doc.Signature.Signature} {doc.Signature.Args[0].Param} {doc.Signature.Current}", "assinatura");
            Type(view, "1,");
            PumpUntil(() => doc.Signature.Current == 1, "segundo parametro");
            Type(view, "2)");
            PumpUntil(() => !doc.Signature.Visible, "fechou");
        }
        finally
        {
            Theme.SetServerChoice("python", new ServerChoice());
            host.DisposeAndWait();
            Directory.Delete(root, true);
        }
    }

    private static void TestLanguageServerInEditorMode()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg lsp ç#{Environment.ProcessId}"), a = Path.Combine(root, "a.py"), lib = Path.Combine(root, "lib.py");
        Theme.SetServerChoice("python", new ServerChoice { Command = FakeServer });
        try
        {
            Directory.CreateDirectory(root);
            File.WriteAllText(a, "x = ERRO + AVISO DICA\r\nsoma(1)\r\n\r\n");
            File.WriteAllText(lib, "def soma(n):\n  pass\n");
            using var form = new MainForm([]) { AskUnsaved = (_, _) => DialogResult.No };
            var asked = new List<string>();
            bool trust = false;
            form.AskTrust = f => { asked.Add(f); return trust; };
            var status = Private<StatusView>(form, "_statusView");
            CodeView Open(string path) => Pump(CallForm<Task<CodeView?>>(form, "OpenFile", path, 0, false))!;
            Pump(CallForm<Task>(form, "OpenInEditorMode", root));
            var host = Private<LanguageServerHost>(form, "_servers");
            Pump(host.Loading);

            // sem confianca nada roda, e so se pergunta uma vez
            var view = Open(a);
            Open(lib);
            Eq(root + "|0", string.Join("|", asked) + "|" + host.Clients.Count, "perguntou uma vez");
            Eq("language servers desligados nesta pasta", status.ServerText, "estado");
            trust = true;
            host.Restart(ServerCatalog.All.First(s => s.Key == "python"));
            Open(a);
            var client = host.Clients.Single();
            PumpUntil(() => client.State == ServerState.Ready && host.Diagnostics.Count() == 2, "server pronto", detail: () => client.StateText + client.Failure);
            PumpUntil(() => status.ServerText.EndsWith("config 2 -32601 40%"), "respostas ao server e andamento", detail: () => status.ServerText);
            if (!Theme.IsTrusted(root) || !Theme.IsTrusted(Path.Combine(root, "sub"))) throw new Exception("nao lembrou a pasta");

            // erros: aba, selo e o trecho no editor
            var errors = Private<NeonGrid>(form, "_findingsList");
            Eq("erro falso7 a.py:1 falso achei ERRO|aviso falso7 a.py:1 falso achei AVISO", string.Join("|", errors.Rows.Select(r => string.Join(" ", r.Cells))), "aba Achados");
            Eq("4-8 11-16", string.Join(" ", view.Diagnostics.Select(d => $"{d.Col}-{d.EndCol}")), "trechos");
            using (var bmp = new Bitmap(800, 600)) view.DrawToBitmap(bmp, new Rectangle(0, 0, 800, 600));
            // F12 leva ao outro arquivo, com o texto que ainda nao foi salvo; Alt+Esquerda volta
            view.Select(1, 0, 0);
            Type(view, "\n");
            view.Select(3, 1, 0);
            Pump(CallForm<Task>(form, "GoToDefinition"));
            Eq("lib.py soma", Path.GetFileName(Current().FilePath) + " " + Current().SelectedText, "definicao");
            Pump(CallForm<Task>(form, "NavigateHistory", -1));
            Eq("a.py 3", Path.GetFileName(Current().FilePath) + " " + Current().CaretLine, "volta");
            view.Select(3, 1, 0);
            Pump(CallForm<Task>(form, "FindReferences"));
            Eq("a.py:3|lib.py:1", string.Join("|", Private<NeonGrid>(form, "_searchResults").Rows.Select(r => r.Cells[0]).Order()), "usos");

            // recarregado do disco, renomeado e fechado
            WaitTask(CallForm<Task>(form, "SaveCurrentFile"));
            PumpUntil(() => status.ServerText.EndsWith("pronto"), "didSave");
            File.WriteAllText(a, "ERRO\n");
            Pump(CallForm<Task>(form, "RefreshOpenFiles"));
            PumpUntil(() => host.Diagnostics.Count() == 1, "texto do disco");
            string renamed = Path.Combine(root, "b.py");
            File.Move(a, renamed);
            Pump(CallForm<Task>(form, "RemapAfterMove", a, renamed));
            PumpUntil(() => host.Diagnostics.Select(d => Path.GetFileName(d.Path)).SequenceEqual(["b.py"]), "nome novo");
            view.Rename(Path.Combine(root, "b.txt"));
            PumpUntil(() => !host.Diagnostics.Any(), "outra linguagem sai do server");
            view.Rename(renamed);
            PumpUntil(() => host.Diagnostics.Count() == 1, "e volta");
            Pump(CallForm<Task>(form, "CloseEditors", (IReadOnlyList<TabItem>)[Private<NeonTabs>(form, "_editorTabs").Selected!]));
            PumpUntil(() => !host.Diagnostics.Any(), "didClose");

            // caiu: avisa, explica e volta com Reiniciar
            var other = Open(lib);
            Type(other, "CAIR ERRO");
            PumpUntil(() => client.State == ServerState.Stopped, "queda");
            Eq("terminou com o código 3|motivo da queda", client.Failure + "|" + client.LastErrors[^1], "motivo");
            if (!status.ServerText.EndsWith("parou")) throw new Exception(status.ServerText);
            Pump(CallForm<Task>(form, "GoToDefinition"));
            if (!status.StateText.StartsWith("F12 precisa de um language server")) throw new Exception(status.StateText);
            K(other, Keys.Control | Keys.Z, 9);
            host.Restart(client.Server);
            var again = host.Clients.Single();
            PumpUntil(() => again.State == ServerState.Ready, "reiniciou");
            Eq(1, asked.Count(f => f == root) - 1, "confianca lembrada");

            // sair da pasta encerra o processo
            Pump(CallForm<Task>(form, "OpenInEditorMode", Path.GetTempPath()));
            Pump(again.Ended);
            Eq(0, errors.Rows.Count, "erros da outra pasta somem");

            CodeView Current() => (CodeView)Private<NeonTabs>(form, "_editorTabs").Selected!.Content;
        }
        finally
        {
            Theme.SetServerChoice("python", new ServerChoice());
            try { Directory.Delete(root, true); }
            catch (IOException) { } // um server que ainda sai nao pode esconder a falha do teste
        }
    }

    private static void TestLintFindingsAndQuickFixes()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-lint-[{Environment.ProcessId}]"), a = Path.Combine(root, "a[1].py"), lib = Path.Combine(root, "lib.py"), saved = Path.Combine(root, ".asmdbg", "lints.json");
        Theme.SetServerChoice("python", new ServerChoice { Command = FakeServer });
        Theme.SetServerChoice("python-lint", new ServerChoice { Command = FakeServer + " --lint" });
        try
        {
            Directory.CreateDirectory(root);
            File.WriteAllText(a, "x = ERRO\ny = AVISO\nz = LINT\n");
            File.WriteAllText(lib, "LINT\n");
            using var form = new MainForm([]) { AskUnsaved = (_, _) => DialogResult.No, AskTrust = _ => true };
            CodeView Open(string path) => Pump(CallForm<Task<CodeView?>>(form, "OpenFile", path, 0, false))!;
            Pump(CallForm<Task>(form, "OpenInEditorMode", root));
            var host = Private<LanguageServerHost>(form, "_servers");
            var status = Private<StatusView>(form, "_statusView");
            Pump(host.Loading);
            Open(lib);
            var view = Open(a);
            var grid = Private<NeonGrid>(form, "_findingsList");
            string Rows() => string.Join("|", grid.Rows.Select(r => $"{r.Cells[0]} {r.Cells[1]} {r.Cells[2]}"));
            const string shown = "erro falso7 a[1].py:1|aviso falso7 a[1].py:2|aviso sem-lint a[1].py:3|aviso sem-lint lib.py:1";
            PumpUntil(() => host.Diagnostics.Count() == 4, "dois servers no mesmo arquivo", detail: Rows);
            Eq(shown, Rows(), "uma lista so");
            Eq(2, host.Clients.Count, "servers");
            PumpUntil(() => status.ServerText.Count(c => c == '·') == 1, "barra de status mostra os dois", detail: () => status.ServerText);

            // supressao: linha, arquivo e pasta; some do editor; o arquivo guardado vale na proxima abertura
            void Suppress(string key, string id, bool remove = false) => Pump(CallForm<Task>(form, "Suppress", key, id, remove));
            Suppress("a[[]1].py:3", "sem-lint");
            Eq("erro falso7 a[1].py:1|aviso falso7 a[1].py:2|aviso sem-lint lib.py:1", Rows(), "linha");
            Eq(2, view.Diagnostics.Count, "sem sublinhado");
            Suppress("*:*", "falso7");
            Eq("aviso sem-lint lib.py:1", Rows(), "pasta");
            Eq("{\"*:*\":[\"falso7\"],\"a[[]1].py:3\":[\"sem-lint\"]}", System.Text.RegularExpressions.Regex.Replace(File.ReadAllText(saved), @"\s", ""), "arquivo");
            Eq("*:*|", new LintSuppressions(root).KeyFor("outro.py", 9, "falso7") + "|" + new LintSuppressions(root).KeyFor("a[1].py", 4, "sem-lint"), "lido de novo");
            File.WriteAllText(saved, "{ quebrado");
            host.ReloadSuppressions();
            Eq(shown, Rows(), "arquivo com erro nao esconde nada");
            try { host.Suppress("*:*", "x", false); throw new Exception("gravou por cima do arquivo com erro"); } catch (InvalidDataException) { }
            Eq("{ quebrado", File.ReadAllText(saved), "arquivo com erro fica");
            File.WriteAllText(saved, "{\"*:*\": [\"falso7\"]}");
            host.ReloadSuppressions();
            Suppress("*:*", "falso7", remove: true);
            Eq(shown, Rows(), "removida");
            if (Directory.Exists(Path.GetDirectoryName(saved))) throw new Exception("sobrou a pasta vazia");

            // a selecao acompanha o achado quando as linhas andam
            grid.SelectedIndex = 1;
            view.Select(1, 0, 0);
            Type(view, "\n");
            PumpUntil(() => Rows().Contains("a[1].py:3") && Rows().Contains("a[1].py:4"), "linhas novas", detail: Rows);
            Eq("a[1].py:3", grid.SelectedRow!.Cells[2], "mesma selecao");
            K(view, Keys.Control | Keys.Z);
            PumpUntil(() => Rows() == shown, "desfeito", detail: Rows);

            // correcoes: menu na linha do cursor, a recomendada primeiro
            ContextMenuStrip? menu = null;
            form.ShowFixMenu = (m, _, _) => menu = m;
            string Titles() => string.Join("|", menu!.Items.Cast<ToolStripItem>().Select(i => i.Text));
            void Fix(int line) { menu = null; view.Select(line, 0, 0); Pump(CallForm<Task>(form, "ShowQuickFixes")); }
            Fix(1);
            Eq("tirar ERRO|apagar arquivo", Titles(), "correcoes da linha");
            menu!.Items[1].PerformClick();
            PumpUntil(() => status.StateText.StartsWith("a correção não pôde ser aplicada"), "nao apaga arquivos");
            Fix(1);
            menu!.Items[0].PerformClick();
            PumpUntil(() => view.SourceText == "x = certo\ny = AVISO\nz = LINT\n", "edicao do resolve", detail: () => view.SourceText + status.StateText);
            Fix(2);
            Eq("trocar AVISO && sair", Titles(), "comando");
            Type(view, "# ");
            menu!.Items[0].PerformClick();
            PumpUntil(() => status.StateText.StartsWith("o texto mudou"), "correcao velha recusada");
            K(view, Keys.Control | Keys.Z);
            Fix(2);
            menu!.Items[0].PerformClick();
            PumpUntil(() => view.SourceText.Contains("y = trocado"), "comando + applyEdit", detail: () => status.StateText);
            Fix(1);
            if (menu != null || status.StateText != "nenhuma correção rápida aqui") throw new Exception("menu sem diagnostico: " + status.StateText);

            // do achado: abre o arquivo dele; a correcao muda os dois arquivos, sem salvar
            PumpUntil(() => grid.Rows.Count == 2, "corrigidos somem", detail: Rows);
            Pump(CallForm<Task>(form, "FixFinding", grid.Rows[1].Tag));
            Eq("tirar LINT", Titles(), "do achado");
            menu!.Items[0].PerformClick();
            PumpUntil(() => grid.Rows.Count == 0, "os dois arquivos", detail: Rows);
            Eq("limpo\n|LINT\n|z = limpo", ((CodeView)Private<NeonTabs>(form, "_editorTabs").Selected!.Content).SourceText + "|" + File.ReadAllText(lib) + "|" + view.SourceText.Split('\n')[2], "aplicado, nao salvo");

            // regras mudaram: so o lint reinicia
            var (main, lint) = (host.Clients.First(c => !c.Server.Lint), host.Clients.First(c => c.Server.Lint));
            string config = Path.Combine(root, "ruff.toml");
            File.WriteAllText(config, "");
            var edited = Open(config);
            Type(edited, "x");
            WaitTask(CallForm<Task>(form, "SaveCurrentFile"));
            if (!host.Clients.Contains(main) || host.Clients.Contains(lint) || host.Clients.Count != 2) throw new Exception("reinicio do lint");
        }
        finally
        {
            Theme.SetServerChoice("python", new ServerChoice());
            Theme.SetServerChoice("python-lint", new ServerChoice());
            try { Directory.Delete(root, true); }
            catch (IOException) { }
        }
    }

    private static void TestLintCatalog()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-eslint-{Environment.ProcessId}"), sub = Path.Combine(root, "a", "b");
        try
        {
            Directory.CreateDirectory(sub);
            string js = Path.Combine(sub, "x.tsx");
            string Of(string path) => ServerCatalog.LintOf(path, Language.ForPath(path)!, root)?.Key ?? "-";
            Eq("- python-lint -", $"{Of(js)} {Of(Path.Combine(sub, "x.py"))} {Of(Path.Combine(sub, "x.c"))}", "sem eslint.config");
            File.WriteAllText(Path.Combine(root, "a", "eslint.config.mjs"), "");
            Eq("javascript-lint", Of(js), "config numa pasta acima");
            var eslint = ServerCatalog.Lints.First(l => l.Key == "javascript-lint");
            foreach (var (name, yes) in new[] { ("eslint.config.js", true), (".eslintrc", true), (".eslintrc.json", true), ("eslint.config.js.bak", false), ("eslint.js", false) }) Eq($"{yes}", $"{eslint.IsConfig(name)}", name);
        }
        finally { Directory.Delete(root, true); }
        var rows = ServerCatalog.Listed.ToList();
        Eq(rows.Count, rows.Select(r => r.Key).Distinct().Count(), "chaves");
        Eq("Python · lint", rows[rows.FindIndex(r => r.Key == "python") + 1].Title, "ao lado da linguagem");
        Eq("ts2304 F401 json regra", string.Join(" ", new[] { ("ts", "2304"), ("Ruff", "F401"), ("json", ""), ("", "regra") }.Select(x => new LspDiagnostic("error", 0, 0, 0, 0, "", x.Item1, x.Item2).Id)), "nome da regra");
    }

    /// <summary>Server que so responde (o do TypeScript 7): pergunta ao abrir e a cada mudanca, e esquece ao fechar.</summary>
    private static void TestLanguageServerPullsDiagnostics()
    {
        string root = Path.GetTempPath();
        Theme.SetServerChoice("python", new ServerChoice { Command = FakeServer + " --pull" });
        using var host = new LanguageServerHost(root, _ => true, _ => { });
        try
        {
            var view = View("ERRO\n", Path.Combine(root, "a.py"));
            host.Attach(view);
            PumpUntil(() => host.Diagnostics.Count() == 1, "ao abrir");
            Type(view, "AVISO ");
            PumpUntil(() => host.Diagnostics.Count() == 2, "ao mudar");
            view.Dispose();
            Eq(0, host.Diagnostics.Count(), "ao fechar");
        }
        finally { Theme.SetServerChoice("python", new ServerChoice()); host.DisposeAndWait(); }
    }

    private static void TestLanguageServersDialog()
    {
        var installs = new List<string>();
        using var dlg = new LanguageServersDialog(null, "python", (key, progress) => { installs.Add(key); progress("50%"); return Task.FromResult(false); });
        Pump(dlg.Loading);
        Eq("Python", dlg.Grid.SelectedRow!.Cells[0], "abre na linguagem do arquivo");
        dlg.CommandBox.Text = "nao-existe-xyz --stdio";
        dlg.SaveCommand();
        if (Theme.ServerChoiceOf("python") != null || !dlg.Note.StartsWith("Programa não encontrado")) throw new Exception("aceitou: " + dlg.Note);
        dlg.CommandBox.Text = FakeServer;
        dlg.SaveCommand();
        Eq(FakeServer, Theme.ServerChoiceOf("python")!.Command, "salvo");
        Eq("instalado", dlg.Grid.SelectedRow!.Cells[2], "estado");
        dlg.ToggleOff();
        Eq("desligado", dlg.Grid.SelectedRow!.Cells[2], "desligado");
        dlg.ToggleOff();
        dlg.CommandBox.Text = "";
        dlg.SaveCommand();
        if (Theme.ServerChoiceOf("python") != null) throw new Exception("vazio = automatico");
        // toda chave do catalogo existe no asmdbg.exe
        var known = ServerCatalog.LoadDownloads();
        Pump(known);
        foreach (var s in ServerCatalog.Listed.Where(s => s.Download != null))
            if (known.Result.All(d => d.Key != s.Download)) throw new Exception("asmdbg servers nao tem " + s.Download);
        if (known.Result.First(d => d.Key == "pyright") is { Path: null })
        {
            if (!dlg.DownloadButton.Enabled || !dlg.DownloadButton.Text.StartsWith("Baixar e instalar (")) throw new Exception("botao: " + dlg.DownloadButton.Text);
            Pump(dlg.Download());
            Eq("pyright", string.Join(",", installs), "instala com o botao");
            if (!dlg.Note.StartsWith("Não deu certo: 50%")) throw new Exception("motivo: " + dlg.Note);
        }
        // Java vem com o SDK da linguagem: o botao abre a pagina
        dlg.Grid.SelectedIndex = ServerCatalog.Listed.ToList().FindIndex(s => s.Key == "java");
        Eq("Abrir a página", dlg.DownloadButton.Text, "sem instalador");
        string opened = "";
        dlg.OpenPage = page => opened = page;
        typeof(Control).GetMethod("OnClick", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!.Invoke(dlg.DownloadButton, [EventArgs.Empty]);
        if (!opened.StartsWith("https://github.com/eclipse-jdtls/")) throw new Exception("pagina: " + opened);
        using var bmp = new Bitmap(dlg.Width, dlg.Height);
        dlg.DrawToBitmap(bmp, new Rectangle(0, 0, dlg.Width, dlg.Height));
    }
}
