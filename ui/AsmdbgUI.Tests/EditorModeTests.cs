using System.Reflection;
using System.Text;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Modo Editor: cor de sintaxe por linguagem, codificacao dos arquivos e a janela sem as acoes de projeto.</summary>
internal static partial class Program
{
    private static string Lexed(string file, string text)
    {
        var lang = Language.ForPath(file) ?? throw new Exception(file + ": sem linguagem");
        var parts = new List<string>();
        int state = 0;
        foreach (string line in text.Split('\n'))
        {
            var tokens = new List<SyntaxToken>();
            state = lang.Lex(line, state, tokens);
            parts.AddRange(tokens.Where(t => t.Kind is not (SyntaxKind.Text or SyntaxKind.Bracket)).Select(t => $"{t.Kind}:{line.Substring(t.Index, t.Length)}"));
        }
        return string.Join("|", parts);
    }

    private static void TestSyntaxOfCommonLanguages()
    {
        foreach (var (file, text, expected) in new[]
        {
            ("a.py", "@cache\ndef f(x): # nota\n    \"\"\"doc\n  if\"\"\"\n    return 'a#b', 0x1F",
                "Directive:@cache|Keyword:def|Comment:# nota|String:\"\"\"doc|String:  if\"\"\"|Keyword:return|String:'a#b'|Number:0x1F"),
            ("a.js", "const s = `a\n${b}`; x = a / b / c; r = /['\"]/g; // fim", "Keyword:const|String:`a|String:${b}`|String:/['\"]/g|Comment:// fim"),
            ("a.rs", "fn f<'a>(s: &'a str) -> char { 'x' }", "Keyword:fn|Keyword:str|Keyword:char|String:'x'"),
            ("a.c", "#include <a.h>\nint x = 1; /* if\n return */ return 'c';", "Directive:#include|Keyword:int|Number:1|Comment:/* if|Comment: return */|Keyword:return|String:'c'"),
            ("a.cpp", "auto n = 1'000'000; char c = 'a';", "Keyword:auto|Number:1'000'000|Keyword:char|String:'a'"),
            ("a.json", "{\"a\": \"b\", \"c\" : [1.5, true]}", "Key:\"a\"|String:\"b\"|Key:\"c\"|Number:1.5|Keyword:true"),
            ("a.yml", "- name: don't # c\n  url: http://x#y\n  on: true", "Key:name|Comment:# c|Key:url|Key:on|Keyword:true"),
            ("a.toml", "[tool.x] # c\nversion = \"1\"", "Directive:[tool.x]|Comment:# c|Key:version|String:\"1\""),
            ("a.html", "<!-- a\nb --><a href=\"x\ny\">if</a>", "Comment:<!-- a|Comment:b -->|Keyword:a|Key:href|String:\"x|String:y\"|Keyword:a"),
            ("a.md", "# T\n- use `x`\n```\ncode\n```\nfim", "Heading:#|Heading:T|Directive:-|String:`x`|String:```|String:code|String:```"),
            ("a.sh", "echo a#b $HOME # c", "Keyword:echo|Directive:$HOME|Comment:# c"),
            ("a.sql", "SELECT 'a''b' -- c", "Keyword:SELECT|String:'a'|String:'b'|Comment:-- c"),
            ("a.css", "a { color: #fff; /* x */ }", "Directive:#fff|Comment:/* x */"),
            ("Makefile", "all: x\n\techo $(CC)", "Key:all|Directive:$"),
        })
            Eq(expected, Lexed(file, text), file);
        Eq("CMake|Dockerfile|INI|", string.Join("|", new[] { @"C:\x\CMakeLists.txt", "dockerfile", ".gitignore", "a.xyz" }.Select(f => Language.ForPath(f)?.Name)), "nome do arquivo");
    }

    /// <summary>O que nao vira token nao e desenhado: os tokens cobrem tudo o que nao e espaco, em ordem, sem sobrepor.</summary>
    private static void TestSyntaxNeverHidesText()
    {
        string[] pieces = ["\"", "'", "`", "\"\"\"", "'''", "/*", "*/", "//", "/", "#", "--", "[[", "]]", "<!--", "-->", "<", ">", "</", "?>", "\\", "{", "}", "[", "]", ":", "=", " ", "\t", "- ",
            "a", "if", "0x1f", "1'000", "..", ".", "$", "@", "@\"", "r#\"", "\"#", "```", "~~~", "rem ", "::", "é", "漢", "😀", "\ud83d", ";", "&", "%", "<#", "#>", "=begin"];
        var random = new Random(7);
        foreach (var lang in Language.All)
            for (int n = 0; n < 1500; n++)
            {
                int state = 0;
                for (int l = 0; l < 3; l++)
                {
                    string line = string.Concat(Enumerable.Range(0, random.Next(0, 9)).Select(_ => pieces[random.Next(pieces.Length)]));
                    var tokens = new List<SyntaxToken>();
                    state = lang.Lex(line, state, tokens);
                    int at = 0;
                    foreach (var t in tokens)
                    {
                        if (t.Index < at || t.Length <= 0 || line[at..t.Index].Trim().Length > 0) throw new Exception($"{lang.Name}: {Show(line)} em {t}");
                        at = t.Index + t.Length;
                    }
                    if (line[at..].Trim().Length > 0) throw new Exception($"{lang.Name}: {Show(line)} perde o fim depois de {at}");
                }
            }
    }

    private static void TestSyntaxFoldsAndEditing()
    {
        static string Folds(CodeView v) => string.Join(" ", v.FoldRegions.Select(r => $"{r.Start}-{r.End}"));
        Eq("1-5 3-4", Folds(View("def f():\n    x = 1\n    if x:\n        y()\n    z()\n\ndef g(): pass\n", "a.py")), "indentacao");
        Eq("1-4", Folds(View("function f() {\n  // }\n  s = '}';\n}\n", "a.js")), "chaves fora de texto e comentario");
        Eq("", Folds(View("a {\nb }\n", "a.txt")), "texto");
        var css = View("a {\n  color: red;\n}\n", "a.css");
        css.Select(2, 0, 0);
        K(css, Keys.Control | Keys.Divide);
        Eq("a {\n  /* color: red; */\n}\n", css.SourceText, "comentario de bloco");
        K(css, Keys.Control | Keys.Divide);
        Eq("a {\n  color: red;\n}\n", css.SourceText, "volta");
        css.Select(2, 0, 0);
        K(css, Keys.Tab);
        Eq("a {\n    color: red;\n}\n", css.SourceText, "Tab de 2 espacos, como o arquivo");
        var py = View("x\n", "a.py");
        K(py, Keys.Control | Keys.Divide);
        Eq("# x\n", py.SourceText, "comentario de linha");
        var json = View("{}\n", "a.json");
        json.Rename("a.py");
        Eq("Python", json.Language.Name, "renomear troca a linguagem");
        // linha minificada nao trava a pintura
        var big = View("/* a\nb */ x = 1;\n" + new string('x', 300_000) + "{\n", "a.js");
        using var bmp = new Bitmap(800, 600);
        var watch = System.Diagnostics.Stopwatch.StartNew();
        big.DrawToBitmap(bmp, new Rectangle(0, 0, 800, 600));
        if (watch.ElapsedMilliseconds > 2000) throw new Exception($"pintura levou {watch.ElapsedMilliseconds} ms");
    }

    private static void TestTextFileKeepsEncoding()
    {
        string path = Path.Combine(Path.GetTempPath(), $"asmdbg-enc-{Environment.ProcessId}.txt");
        try
        {
            byte[] all = Enumerable.Range(1, 255).Select(b => (byte)b).ToArray();
            foreach (var (name, bytes) in new (string, byte[])[]
            {
                ("UTF-8", Encoding.UTF8.GetBytes("ação 漢\n")), ("UTF-8", []), ("UTF-8 com BOM", [0xEF, 0xBB, 0xBF, .. "ação"u8]), ("UTF-16 LE", [0xFF, 0xFE, .. Encoding.Unicode.GetBytes("ação")]),
                ("UTF-16 BE", [0xFE, 0xFF, .. Encoding.BigEndianUnicode.GetBytes("ação")]), ("Windows-1252", all),
            })
            {
                File.WriteAllBytes(path, bytes);
                var (text, encoding) = TextFile.Read(path);
                Eq(name, TextFile.NameOf(encoding), "codificacao");
                if (text.StartsWith('\uFEFF')) throw new Exception(name + ": BOM no texto");
                TextFile.Write(path, text, encoding);
                if (!File.ReadAllBytes(path).SequenceEqual(bytes)) throw new Exception(name + ": bytes mudaram");
            }
            var ansi = TextFile.Decode([0xE7]).Encoding;
            Eq("UTF-8", TextFile.NameOf(TextFile.Write(path, "ç漢", ansi)), "sem representacao");
            Eq("ç漢", File.ReadAllText(path), "nada se perde");
        }
        finally { File.Delete(path); }
    }

    private static void TestSearchExcerpt()
    {
        Eq("(a = b, 4, 1)", MainForm.SearchExcerpt("\t  a = b", 7, 1).ToString(), "linha comum");
        string min = new string('x', 5000) + "ALVO" + new string('y', 5000);
        var (text, col, len) = MainForm.SearchExcerpt(min, 5000, 4);
        Eq("ALVO", text.Substring(col, len), "trecho da linha enorme");
        if (text.Length > 401) throw new Exception("trecho grande: " + text.Length);
    }

    private static T CallForm<T>(MainForm form, string method, params object?[] args) =>
        (T)typeof(MainForm).GetMethod(method, BindingFlags.NonPublic | BindingFlags.Instance)!.Invoke(form, args)!;

    private static void WaitTask(Task task)
    {
        var watch = System.Diagnostics.Stopwatch.StartNew();
        while (!task.IsCompleted && watch.ElapsedMilliseconds < 15000) { Application.DoEvents(); Thread.Sleep(5); }
        if (!task.IsCompleted) throw new Exception("tarefa nao terminou");
        task.GetAwaiter().GetResult();
    }

    /// <summary>Pasta qualquer, sem servidor: abrir, editar, salvar, buscar e o que muda no disco por fora.</summary>
    private static void TestEditorModeWindow()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg-editor-{Environment.ProcessId}");
        string py = Path.Combine(root, "a.py"), latin = Path.Combine(root, "sub", "velho.txt");
        try
        {
            Directory.CreateDirectory(Path.Combine(root, "sub"));
            Directory.CreateDirectory(Path.Combine(root, "node_modules"));
            File.WriteAllText(py, "def alvo():\r\n  pass\r\n");
            File.WriteAllBytes(latin, [(byte)'a', 0xE7, (byte)'\n']);
            File.WriteAllText(Path.Combine(root, "node_modules", "x.js"), "alvo");
            File.WriteAllBytes(Path.Combine(root, "b.bin"), [0, .. "alvo"u8]);
            using var form = new MainForm([]);
            form.AskTrust = _ => false; // o computador pode ter um language server de Python
            var asked = new List<string>();
            var answer = DialogResult.Cancel;
            form.AskUnsaved = (_, title) => { asked.Add(title); return answer; };
            var status = Private<StatusView>(form, "_statusView");
            CodeView Open(string path)
            {
                var task = CallForm<Task<CodeView?>>(form, "OpenFile", path, 0, false);
                WaitTask(task);
                return task.Result!;
            }

            WaitTask(CallForm<Task>(form, "OpenInEditorMode", root + "\\"));
            Eq("Achados|Saída|Terminal|Busca", string.Join("|", Private<NeonTabs>(form, "_bottomTabs").Items.Select(i => i.Text)), "abas de baixo");
            Eq("Projeto", string.Join("|", Private<NeonTabs>(form, "_leftTabs").Items.Select(i => i.Text)), "abas da esquerda");
            var bar = Private<TopBar>(form, "_top");
            Eq("Abrir este .html|Abrir no Modo Editor…|Docs|Endereço do projeto…|Foco|Menu|Navegador|Novo|Projeto|Salvar", string.Join("|", Reachable(bar).Order(StringComparer.Ordinal)), "barra");
            if (!Theme.IsEditorFolder(root)) throw new Exception("recente nao lembra o modo");

            var view = Open(py);
            view.Select(2, 2, 0);
            Eq("linha 2, coluna 3", status.LocationText, "posicao");
            Eq("Python · UTF-8 · CRLF", status.DetailText, "detalhe");
            int breakpoints = 0;
            view.BreakpointToggled += _ => breakpoints++;
            Click(view, MouseButtons.Left, new Point(5, 5));
            Eq(0, breakpoints, "margem sem breakpoint");

            var old = Open(latin);
            Eq("aç\n", old.SourceText, "Windows-1252");
            K(old, Keys.End);
            Type(old, "é");
            WaitTask(CallForm<Task>(form, "SaveCurrentFile"));
            Eq("61-E7-E9-0A", BitConverter.ToString(File.ReadAllBytes(latin)), "salvo como estava");

            // busca: fora node_modules e binario; o texto nao salvo conta
            Type(view, "# alvo ");
            Private<TextBox>(form, "_searchBox").Text = "alvo";
            WaitTask(CallForm<Task>(form, "SearchProject"));
            Eq("a.py:1|a.py:2", string.Join("|", Private<NeonGrid>(form, "_searchResults").Rows.Select(r => r.Cells[0])), "busca");

            // o disco mudou com alteracao no editor: nao perde o que foi digitado
            string typed = view.SourceText;
            File.WriteAllText(py, "outro programa\n");
            WaitTask(CallForm<Task>(form, "RefreshOpenFiles"));
            Eq(typed, view.SourceText, "texto digitado");
            if (!status.StateText.Contains("mudou no disco")) throw new Exception("sem aviso: " + status.StateText);
            Open(py);
            Eq(typed, view.SourceText, "abrir de novo tambem nao");

            // outra pasta com alteracao: cancelar deixa tudo como estava; salvar grava
            string other = Path.Combine(root, "sub");
            WaitTask(CallForm<Task>(form, "OpenInEditorMode", other));
            Eq("Abrir outra pasta", string.Join("|", asked), "perguntou");
            Eq(root, Private<string>(form, "_editorFolder"), "cancelado");
            answer = DialogResult.Yes;
            WaitTask(CallForm<Task>(form, "OpenInEditorMode", other));
            Eq(other, Private<string>(form, "_editorFolder"), "abriu");
            Eq(typed, File.ReadAllText(py), "salvou antes");
            Eq("|", status.LocationText + "|" + status.DetailText, "sem arquivo");
            string plain = Path.Combine(other, "LEIA");
            File.WriteAllText(plain, "x");
            Eq("Texto", Open(plain).Language.Name, "tipo desconhecido e texto, nao asm");
        }
        finally { Directory.Delete(root, true); }
    }

    private static void TestEditorModeLayout()
    {
        using var form = new MainForm([]);
        var shell = Private<ShellLayout>(form, "_shell");
        shell.Dock = DockStyle.None;
        shell.Size = new Size(Theme.S(1400), Theme.S(900));
        Rectangle Of(string pane) => Private<Control>(form, pane).Bounds;
        string Debug() => $"{Of("_paneCode")}{Of("_paneBottom")}{Of("_paneRegs")}{Of("_paneFrames")}{Of("_paneStack")}";
        string before = Debug();
        shell.EditorMode = true;
        int right = Of("_statusView").Right;
        Eq(right, Of("_paneCode").Right, "codigo ate a direita");
        Eq(right, Of("_paneBottom").Right, "abas de baixo ate a direita");
        shell.FocusMode = true;
        Eq(Of("_statusView").Top - Theme.S(8), Of("_paneCode").Bottom, "no foco a barra de status continua");
        Eq(right, Of("_paneCode").Right, "foco");
        shell.FocusMode = false;
        shell.EditorMode = false;
        Eq(before, Debug(), "de volta ao projeto");
    }

    private static void TestBrowserAddresses()
    {
        foreach (var (typed, address) in new (string, string?)[]
        {
            ("3000", "http://localhost:3000/"), (" :5173/app?x=1#y ", "http://localhost:5173/app?x=1#y"), ("localhost:8080/a b", null), ("localhost", "http://localhost/"),
            ("127.0.0.1:80", "http://127.0.0.1/"), ("[::1]:4000", "http://[::1]:4000/"), ("loja.localhost", "http://loja.localhost/"), ("exemplo.com/x", "https://exemplo.com/x"),
            ("exemplo.com:8080", "http://exemplo.com:8080/"), ("http://exemplo.com", "http://exemplo.com/"), ("HTTPS://exemplo.com", "https://exemplo.com/"), ("99999", null),
            ("", null), ("file:///C:/x.exe", null), (@"C:\x.exe", null), ("C:/x.exe", null), ("javascript:alert(1)", null), ("ftp://x.com", null), ("http://", null), ("mailto:a@b.c", null),
        }) Eq(address ?? "-", WebBrowserLauncher.Normalize(typed) ?? "-", typed);
        foreach (var (path, page) in new[] { ("a.HTML", true), ("a.htm", true), ("a.svg", true), ("a.css", false), ("html", false) }) Eq($"{page}", $"{WebBrowserLauncher.IsPage(path)}", path);
        if (WebBrowserLauncher.DefaultProgram() is { } program && !File.Exists(program)) throw new Exception(program);
    }

    private static void TestBrowserButton()
    {
        string root = Path.Combine(Path.GetTempPath(), $"asmdbg web #{Environment.ProcessId}"), page = Path.Combine(root, "ação 1.html"), css = Path.Combine(root, "a.css");
        try
        {
            Directory.CreateDirectory(root);
            File.WriteAllText(page, "<p>\n");
            File.WriteAllText(css, "a {}\n");
            using var form = new MainForm([]) { AskTrust = _ => false };
            List<string> opened = [], labels = [];
            var answers = new Queue<string?>();
            form.StartBrowser = opened.Add;
            form.AskAddress = (label, value) => { labels.Add(label[..12] + "=" + value); return answers.Dequeue(); };
            var button = Private<BarButton>(form, "_btnBrowser");
            var thisPage = button.Menu[0]!;
            if (button.Visible) throw new Exception("botao fora do Modo Editor");
            CodeView Open(string path) => Pump(CallForm<Task<CodeView?>>(form, "OpenFile", path, 0, false))!;
            void Press() => typeof(MainForm).GetMethod("OnKeyDown", System.Reflection.BindingFlags.NonPublic | System.Reflection.BindingFlags.Instance)!
                .Invoke(form, [new KeyEventArgs(Keys.F5 | Keys.Control)]);
            Pump(CallForm<Task>(form, "OpenInEditorMode", root));
            if (!button.Visible) throw new Exception("sem botao");

            // sem pagina nem endereco: pergunta; cancelar nao abre nada
            var style = Open(css);
            Eq("False", $"{thisPage.Enabled}", "css nao e pagina");
            answers.Enqueue(null);
            Press();
            Eq("Endereço (ex=|0", string.Join("|", labels) + "|" + opened.Count, "cancelado");

            // o .html atual, com tudo salvo antes
            Type(style, "b");
            var html = Open(page);
            Type(html, "x");
            Eq("True", $"{thisPage.Enabled}", "html e pagina");
            Press();
            Eq(Lsp.UriOf(page), opened[^1], "pagina atual");
            if (opened[^1].Any(c => c is ' ' or '"')) throw new Exception("endereco com espaco");
            Eq("x<p>\n|ba {}\n", File.ReadAllText(page) + "|" + File.ReadAllText(css), "salvou antes");

            // endereco errado volta com o que foi digitado; o certo vale para o botao e fica lembrado
            labels.Clear();
            answers.Enqueue("ftp://x");
            answers.Enqueue("5173");
            Pump(button.Menu[2]!.Action());
            Eq("Endereço (ex=|Endereço inv=ftp://x", string.Join("|", labels), "perguntas");
            Eq(1, opened.Count, "guardar nao abre");
            Press();
            Eq("http://localhost:5173/", opened[^1], "endereco do projeto");
            Pump(thisPage.Action());
            Eq(Lsp.UriOf(page), opened[^1], "este .html mesmo com endereco");
            Eq("http://localhost:5173/", Theme.BrowserAddress(root.ToUpperInvariant() + "\\") ?? "", "lembrado");

            // vazio volta ao .html atual
            answers.Enqueue(" ");
            Pump(button.Menu[2]!.Action());
            if (Theme.BrowserAddress(root) != null) throw new Exception("nao apagou");
            Press();
            Eq(Lsp.UriOf(page), opened[^1], "sem endereco");
        }
        finally { Theme.SetBrowserAddress(root, null); Directory.Delete(root, true); }
    }

    private static void TestRecentsRememberTheMode()
    {
        string a = Path.Combine(Path.GetTempPath(), "recente-a"), b = Path.Combine(Path.GetTempPath(), "recente-b");
        Theme.AddRecentProject(a, editorMode: true);
        Theme.AddRecentProject(b);
        using var start = new StartPanel { Size = new Size(900, 500) };
        Eq("Projeto|Editor", string.Join("|", start.Grid.Rows.Take(2).Select(r => r.Cells[1])), "modos");
        Theme.AddRecentProject(a);
        if (Theme.IsEditorFolder(a)) throw new Exception("vale o ultimo modo");
        Theme.RemoveRecentProject(a);
        Theme.RemoveRecentProject(b);
    }

    private static void TestTreeOpensADriveRoot()
    {
        string drive = Path.GetPathRoot(Environment.SystemDirectory)!;
        using var tree = new ProjectTree { Size = new Size(300, 400) };
        tree.SetRoot(drive);
        Eq(drive, tree.Root!, "raiz");
        string windows = Path.GetDirectoryName(Environment.SystemDirectory)!;
        if (!tree.Rows.Any(r => ProjectTree.SamePath(r.Path, windows))) throw new Exception("nao listou a raiz do disco");
        tree.Reveal(Environment.SystemDirectory);
        Eq(Environment.SystemDirectory.ToLowerInvariant(), tree.SelectedPath!.ToLowerInvariant(), "revelar");
    }
}
