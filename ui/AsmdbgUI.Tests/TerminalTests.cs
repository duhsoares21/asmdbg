using System.Diagnostics;
using System.Text;
using AsmdbgUI;

namespace AsmdbgUI.Tests;

/// <summary>Terminal: emulador VT (bytes entram, a tela e conferida), teclas e um programa de verdade no ConPTY.
/// Nos textos daqui, "^[" vale ESC.</summary>
internal static partial class Program
{
    private static string Vt(string text) => text.Replace("^[", "\x1b");

    private static (TerminalScreen Screen, TerminalParser Parser) Terminal(int columns, int rows, string text = "", int history = 100)
    {
        var screen = new TerminalScreen(columns, rows, history);
        var parser = new TerminalParser(screen);
        parser.Write(Vt(text));
        return (screen, parser);
    }

    /// <summary>Linhas da tela separadas por '|'.</summary>
    private static string Rows(TerminalScreen s) => string.Join("|", Enumerable.Range(0, s.Rows).Select(y => s.ScreenLine(y).ToString()));
    private static string HistoryRows(TerminalScreen s) => string.Join("|", Enumerable.Range(0, s.History.Count).Select(i => s.History[i].ToString()));
    private static string CursorOf(TerminalScreen s) => $"{s.CursorX},{s.CursorY}";

    /// <summary>Uma tela de 10x4 depois do texto: linhas e cursor.</summary>
    private static void Shows(string text, string rows, string cursor, string what)
    {
        var (s, _) = Terminal(10, 4, text);
        Eq(rows, Rows(s), what);
        Eq(cursor, CursorOf(s), what + " (cursor)");
    }

    private static void TestTerminalTextAndWrap()
    {
        Shows("ab\r\ncd", "ab|cd||", "2,1", "duas linhas");
        Shows("0123456789", "0123456789|||", "9,0", "linha cheia nao quebra ainda");
        Shows("0123456789\r\nx", "0123456789|x||", "1,1", "linha cheia e CR LF nao pula linha");
        Shows("0123456789ab", "0123456789|ab||", "2,1", "quebra");
        Shows("^[[?7l0123456789ab", "012345678b|||", "9,0", "sem quebra automatica");
        Shows("abc\b\bX", "aXc|||", "2,0", "backspace so anda");
        Shows("a\tb", "a       b|||", "9,0", "tab");
        var (s, _) = Terminal(10, 2, "1\r\n2\r\n3\r\n4");
        Eq("3|4", Rows(s), "rolou");
        Eq("1|2", HistoryRows(s), "historico");
    }

    private static void TestTerminalCursorAndErase()
    {
        Shows("^[[2;3Hx", "|  x||", "3,1", "CUP");
        Shows("^[[99;99Hx", "|||         x", "9,3", "CUP fora da tela");
        Shows("abc^[[2Dx^[[B^[[Gy", "axc|y||", "1,1", "CUB, CUD e CHA");
        Shows("abcdef^[[3G^[[K", "ab|||", "2,0", "EL 0");
        Shows("abcdef^[[3G^[[1K", "   def|||", "2,0", "EL 1");
        Shows("a\r\nb\r\nc^[[2;1H^[[J", "a|||", "0,1", "ED 0");
        Shows("a\r\nb\r\nc^[[2;1H^[[1J", "||c|", "0,1", "ED 1");
        Shows("abcdef^[[2G^[[2P", "adef|||", "1,0", "DCH");
        Shows("abcdef^[[2G^[[2@", "a  bcdef|||", "1,0", "ICH");
        Shows("abcdef^[[2G^[[2X", "a  def|||", "1,0", "ECH");
        Shows("a\r\nb\r\nc^[[1;1H^[[L", "|a|b|c", "0,0", "IL");
        Shows("a\r\nb\r\nc^[[1;1H^[[M", "b|c||", "0,0", "DL");
        Shows("ab^[7^[[3;3Hx^[8c", "abc||  x|", "3,0", "salvar e restaurar o cursor");
        Shows("ab^[[3b", "abbbb|||", "5,0", "REP");
    }

    private static void TestTerminalScrollRegion()
    {
        var (s, p) = Terminal(10, 4, "a\r\nb\r\nc\r\nd^[[2;3r^[[3;1H\n");
        Eq("a|c||d", Rows(s), "so a regiao rola");
        Eq("", HistoryRows(s), "regiao no meio nao vai para o historico");
        p.Write(Vt("^[[2;1H^[M"));
        Eq("a||c|d", Rows(s), "RI no topo da regiao");
        p.Write(Vt("^[[r^[[S"));
        Eq("|c|d|", Rows(s), "SU na tela toda");
        Eq("a", HistoryRows(s), "SU na tela toda vai para o historico");
    }

    private static void TestTerminalColors()
    {
        var (s, _) = Terminal(40, 1, "^[[1;31ma^[[38;5;200;4mb^[[0;38;2;1;2;3mc^[[38:2::4:5:6md^[[48:5:9me^[[39;49mf^[[58;5;1mg^[[4:0;97;100mh");
        var line = s.ScreenLine(0);
        void Cell(int x, TerminalColor fore, TerminalColor back, CellStyle style)
        {
            var c = line[x];
            if (c.Fore != fore || c.Back != back || c.Style != style) throw new Exception($"celula {x}: {c.Fore} {c.Back} {c.Style}");
        }
        Cell(0, TerminalColor.Indexed(1), default, CellStyle.Bold);
        Cell(1, TerminalColor.Indexed(200), default, CellStyle.Bold | CellStyle.Underline);
        Cell(2, TerminalColor.FromRgb(1, 2, 3), default, CellStyle.None);
        Cell(3, TerminalColor.FromRgb(4, 5, 6), default, CellStyle.None);
        Cell(4, TerminalColor.FromRgb(4, 5, 6), TerminalColor.Indexed(9), CellStyle.None);
        Cell(5, default, default, CellStyle.None);
        Cell(6, default, default, CellStyle.None);   // a cor do sublinhado (58) nao vira piscante nem negrito
        Cell(7, TerminalColor.Indexed(15), TerminalColor.Indexed(8), CellStyle.None);
        if (TerminalColor.FromRgb(4, 5, 6).Rgb != Color.FromArgb(4, 5, 6)) throw new Exception("RGB");
        // apagar pinta com o fundo em uso
        var (e, _) = Terminal(5, 1, "^[[44m^[[K");
        if (e.ScreenLine(0)[4].Back != TerminalColor.Indexed(4)) throw new Exception("EL sem a cor de fundo");
    }

    private static void TestTerminalWideAndCombining()
    {
        var (s, p) = Terminal(6, 2, "a漢e\u0301😀");
        Eq("a漢e\u0301😀", s.ScreenLine(0).ToString(), "larguras");
        Eq("5,0", CursorOf(s), "cursor na ultima coluna");
        p.Write(Vt("^[[3Gx"));
        Eq("a xe\u0301😀", s.ScreenLine(0).ToString(), "escrever na metade apaga a outra");
        var (w, _) = Terminal(3, 2, "ab漢c");
        Eq("ab|漢c", Rows(w), "nao cabe na ultima coluna: desce inteiro");
        Eq("ab漢c", w.TextBetween(0, 0, 1, 3), "copiar nao inventa espaco na sobra");
    }

    private static void TestTerminalAlternateScreen()
    {
        var (s, p) = Terminal(10, 2, "um\r\ndois^[[?1049h^[[Hx\r\n\r\n\r\ny");
        if (!s.IsAlternate || s.LineCount != 2) throw new Exception("nao entrou na alternativa");
        Eq("", HistoryRows(s), "a alternativa nao tem historico");
        p.Write(Vt("^[[?1049l"));
        Eq("um|dois", Rows(s), "a principal volta");
        Eq("4,1", CursorOf(s), "o cursor volta");
    }

    private static void TestTerminalUnknownSequencesAreSkipped()
    {
        Shows("a^[]8;;http://x^[\\b^[]0;titulo\ac", "abc|||", "3,0", "OSC");
        Shows("a^[P1$qm^[\\b^[_x^[\\c", "abc|||", "3,0", "DCS e APC");
        Shows("a^[[>4;1mb^[[?u^[[8;4;10tc^[(Bd", "abcd|||", "4,0", "CSI e ESC desconhecidos");
        Shows("^[(0lqk^[(Bx", "┌─┐x|||", "4,0", "linhas do VT100");
        var (s, _) = Terminal(10, 1, "^[]0;C:\\pasta; ação\a");
        Eq("C:\\pasta; ação", s.Title, "titulo");
        // numero enorme nao pode travar nem estourar
        Shows("^[[99999999999999Cx^[[99999999999b^[[2147483647A", "xxxxxxxxxx|xxxxxxxxxx|xxxxxxxxxx|xxxxxxxxxx", "9,0", "numeros enormes");
    }

    /// <summary>A mesma saida, inteira ou partida em qualquer byte, da a mesma tela.</summary>
    private static void TestTerminalSplitInput()
    {
        byte[] bytes = Encoding.UTF8.GetBytes(Vt("ação 漢😀^[[1;31mx^[[0m^[]0;título\a^[[2;3Hy^[[38;2;1;2;3mz^[(0q^[(B"));
        string whole = After(bytes.Length);
        for (int size = 1; size < 8; size++) Eq(whole, After(size), "pedacos de " + size);

        string After(int size)
        {
            var (s, p) = Terminal(20, 3);
            for (int i = 0; i < bytes.Length; i += size) p.Write(bytes.AsSpan(i, Math.Min(size, bytes.Length - i)));
            return Rows(s) + s.Title + CursorOf(s) + s.ScreenLine(1)[3].Fore;
        }
    }

    private static void TestTerminalReplies()
    {
        var (_, p) = Terminal(10, 4, "ab");
        var replies = new StringBuilder();
        p.Reply = r => replies.Append(r);
        p.Write(Vt("^[[6n^[[5n^[[c^[[?25$p^[[?9999$p"));
        Eq(Vt("^[[1;3R^[[0n^[[?62;22c^[[?25;1$y^[[?9999;0$y"), replies.ToString(), "respostas");
    }

    private static void TestTerminalResizeReflows()
    {
        var (s, _) = Terminal(10, 3, "0123456789abcdef\r\nz");
        s.Resize(8, 3);
        Eq("01234567|89abcdef|z", Rows(s), "mais estreita");
        Eq("1,2", CursorOf(s), "cursor");
        s.Resize(5, 3);
        Eq("abcde|f|z", Rows(s), "nao cabe");
        Eq("01234|56789", HistoryRows(s), "sobe para o historico");
        s.Resize(20, 3);
        Eq("0123456789", HistoryRows(s), "o historico acompanha a largura");
        Eq("abcdef|z|", Rows(s), "mais larga: o que ja subiu nao desce");
        Eq("0123456789abcdef\r\nz", s.TextBetween(0, 0, 2, 20), "copiar emenda a linha partida entre o historico e a tela");
        s.Resize(20, 1);
        Eq("z", Rows(s), "mais baixa: a linha do cursor fica");
        Eq("1,0", CursorOf(s), "cursor na tela baixa");
    }

    private static void TestTerminalHeightChangeKeepsEmptyLines()
    {
        // a linha 1 quebrou e a continuacao foi apagada: as duas continuam existindo
        var (s, _) = Terminal(5, 3, "abcdefg^[[2K\r\nz");
        s.Resize(5, 4);
        Eq("abcde||z|", Rows(s), "so a altura mudou");
        // linha so com cor de fundo abaixo do cursor
        var (c, _) = Terminal(5, 3, "^[[3;1H^[[44m^[[K^[[Ha");
        c.Resize(5, 4);
        if (c.ScreenLine(2)[0].Back != TerminalColor.Indexed(4)) throw new Exception("a cor de fundo sumiu ao aumentar a tela");
        c.Resize(5, 2);
        Eq("", HistoryRows(c), "linha sem texto nao empurra as outras para o historico");
        Eq("a|", Rows(c), "tela baixa");
    }

    private static void TestTerminalResizeInAlternateKeepsMain()
    {
        var (s, p) = Terminal(10, 3, "0123456789ab^[[?1049h^[[Hvim");
        s.Resize(6, 3);
        Eq("vim||", Rows(s), "alternativa");
        p.Write(Vt("^[[?1049lZ"));
        Eq("012345|6789ab|Z", Rows(s), "principal refeita na largura nova");
    }

    private static void TestTerminalHistoryLimit()
    {
        var (s, p) = Terminal(10, 1, "", history: 3);
        for (int i = 0; i < 10; i++) p.Write(i + "\r\n");
        Eq("7|8|9", HistoryRows(s), "so as ultimas");
        if (s.History.Dropped != 7) throw new Exception("descartadas: " + s.History.Dropped);
        s.Resize(5, 1);
        Eq("7|8|9", HistoryRows(s), "a ordem se mantem depois de refazer a largura");
        p.Write(Vt("x\r\n^[[3J"));
        Eq("", HistoryRows(s), "ED 3 limpa o historico");
    }

    /// <summary>Lixo e mudancas de tamanho ao acaso: nada pode lancar excecao nem tirar o cursor da tela.</summary>
    private static void TestTerminalSurvivesGarbage()
    {
        string[] pieces = ["\x1b[", "\x1b]", "\x1bP", "\x1b", ";", ":", "?", "38", "2", "5", "9999999999", "m", "H", "J", "K", "L", "M", "P", "@", "X", "S", "T",
            "r", "A", "B", "C", "D", "b", "Z", "g", "h", "l", "?6h", "?1049h", "?1049l", "?7l", "?7h", "4h", "\a", "\r", "\n", "\t", "\b", "漢", "😀", "\u0301", "texto comum ", "\x1bM", "\u001b7", "\u001b8", "\u001bc", "\u001b#8"];
        for (int seed = 0; seed < 300; seed++)
        {
            var random = new Random(seed);
            var (s, p) = Terminal(random.Next(1, 30), random.Next(1, 12), history: random.Next(0, 20));
            for (int i = 0; i < 400; i++)
            {
                if (random.Next(20) == 0) s.Resize(random.Next(1, 30), random.Next(1, 12));
                else p.Write(pieces[random.Next(pieces.Length)]);
                if (s.CursorX < 0 || s.CursorX >= s.Columns || s.CursorY < 0 || s.CursorY >= s.Rows) throw new Exception($"semente {seed}: cursor {CursorOf(s)}");
            }
            s.TextBetween(0, 0, s.LineCount - 1, s.Columns);
        }
    }

    private static void TestTerminalKeys()
    {
        var (s, p) = Terminal(10, 2);
        string? Key(Keys k) => TerminalKeys.Encode(k, s);
        void Is(string? expected, Keys k) => Eq(expected == null ? "(texto)" : Vt(expected), Key(k) ?? "(texto)", k.ToString());
        Is("^[[A", Keys.Up);
        Is("^[[1;5C", Keys.Control | Keys.Right);
        Is("^[[15~", Keys.F5);
        Is("^[[3;2~", Keys.Shift | Keys.Delete);
        Is("\x03", Keys.Control | Keys.C);
        Is("^[x", Keys.Alt | Keys.X);
        Is("^[[Z", Keys.Shift | Keys.Tab);
        Is("\x7f", Keys.Back);
        Is(null, Keys.A);
        Is(null, Keys.Shift | Keys.A);
        Is(null, Keys.Control | Keys.Alt | Keys.Q);   // AltGr+Q = '/' no teclado brasileiro
        Is(null, Keys.OemQuestion);
        p.Write(Vt("^[[?1h"));
        Is("^[OA", Keys.Up);
        p.Write(Vt("^[[?9001h"));
        if (Key(Keys.Shift | Keys.Enter) is not { } enter || !enter.StartsWith(Vt("^[[13;"), StringComparison.Ordinal) || !enter.Contains(";13;1;16;1_", StringComparison.Ordinal))
            throw new Exception("Shift+Enter inteiro");
        Is(null, Keys.A);
    }

    private static void TestTerminalPasteAndMouse()
    {
        var (s, p) = Terminal(10, 2);
        Eq("a\rb\tc[31m", TerminalKeys.Paste("a\r\nb\tc\x1b[31m\0", s), "colar tira controles");
        p.Write(Vt("^[[?2004h"));
        Eq(Vt("^[[200~x[201~y^[[201~"), TerminalKeys.Paste(Vt("x^[[201~y"), s), "o texto nao fecha o proprio colar");
        if (TerminalKeys.Mouse(0, 1, 1, true, false, Keys.None, s) != null) throw new Exception("mouse sem o programa pedir");
        p.Write(Vt("^[[?1002;1006h"));
        Eq(Vt("^[[<0;2;3M"), TerminalKeys.Mouse(0, 1, 2, true, false, Keys.None, s)!, "clique");
        Eq(Vt("^[[<0;2;3m"), TerminalKeys.Mouse(0, 1, 2, false, false, Keys.None, s)!, "soltar");
        Eq(Vt("^[[<48;2;3M"), TerminalKeys.Mouse(0, 1, 2, true, true, Keys.Control, s)!, "arrastar com Ctrl");
        if (TerminalKeys.Mouse(TerminalKeys.NoButton, 1, 2, false, true, Keys.None, s) != null) throw new Exception("movimento sem botao no modo 1002");
    }

    // ───────────── ConPTY ─────────────
    private static void WaitFor(Func<bool> condition, string what, int milliseconds = 15000)
    {
        var clock = Stopwatch.StartNew();
        while (!condition())
        {
            if (clock.ElapsedMilliseconds > milliseconds) throw new Exception("tempo esgotado: " + what);
            Thread.Sleep(20);
        }
    }

    private static string AllText(TerminalSession t)
    {
        lock (t.Sync) return t.Screen.TextBetween(0, 0, t.Screen.LineCount - 1, t.Screen.Columns);
    }

    private static void TestTerminalRunsCmd()
    {
        string folder = Directory.CreateDirectory(Path.Combine(Path.GetTempPath(), "asmdbg-terminal ação")).FullName;
        try
        {
            int? code = null;
            using var t = new TerminalSession("cmd.exe /d /q /k prompt $G", folder, 60, 8);
            t.Exited += c => code = c;
            t.Begin();
            WaitFor(() => AllText(t).Contains('>'), "o prompt");
            t.Send("cd");
            t.SendKey(Keys.Enter);
            WaitFor(() => AllText(t).Contains(folder, StringComparison.OrdinalIgnoreCase), "a pasta: " + AllText(t));
            t.Paste("for /l %i in (1,1,30) do @echo linha %i\n");
            WaitFor(() => AllText(t).Contains("linha 30", StringComparison.Ordinal), "o laco");
            if (!AllText(t).Contains("linha 1\r\n", StringComparison.Ordinal)) throw new Exception("o comeco nao ficou no historico");
            t.Resize(40, 12);
            t.Send("mode con\r");
            WaitFor(() => AllText(t).Contains("40", StringComparison.Ordinal), "o tamanho novo: " + AllText(t));
            t.Send("exit 7\r");
            WaitFor(() => code != null, "a saida");
            if (code != 7) throw new Exception("codigo " + code);
        }
        finally { Directory.Delete(folder); }
    }

    [System.Runtime.InteropServices.DllImport("kernel32.dll")] private static extern bool SetConsoleCtrlHandler(IntPtr handler, bool add);

    /// <summary>Quem abriu o asmdbg pode ter ligado "ignorar Ctrl+C", que os filhos herdam: no terminal ele tem de funcionar.</summary>
    private static void TestTerminalControlCStopsProgram()
    {
        SetConsoleCtrlHandler(IntPtr.Zero, true);
        try
        {
            using var t = new TerminalSession("cmd.exe /d /q /k prompt $G", Path.GetTempPath(), 80, 8);
            t.Begin();
            t.Send("ping -n 60 127.0.0.1\r");
            WaitFor(() => AllText(t).Contains("TTL", StringComparison.Ordinal), "o ping");
            t.SendKey(Keys.Control | Keys.C);
            t.Send("echo de^volta\r");
            WaitFor(() => AllText(t).Contains("devolta", StringComparison.Ordinal), "o Ctrl+C");
        }
        finally { SetConsoleCtrlHandler(IntPtr.Zero, false); }
    }

    private static void TestTerminalDisposeClosesPrograms()
    {
        var t = new TerminalSession("cmd.exe /d /q /c ping -n 60 127.0.0.1", Path.GetTempPath(), 60, 8);
        t.Begin();
        WaitFor(() => AllText(t).Contains("127.0.0.1", StringComparison.Ordinal), "o ping");
        using var shell = Process.GetProcessById(t.ProcessId);
        t.Dispose();
        if (!shell.WaitForExit(15000)) throw new Exception("o shell continuou rodando");
        t.Send("x");
        t.Resize(20, 5);   // depois de fechado nao faz nada nem lanca

        // fechar sem nunca ter comecado a ler
        var unread = new TerminalSession("cmd.exe /d /q", Path.GetTempPath(), 60, 8);
        using var idle = Process.GetProcessById(unread.ProcessId);
        unread.Dispose();
        if (!idle.WaitForExit(15000)) throw new Exception("o shell nao lido continuou rodando");
    }

    private static void TestTerminalMissingProgram()
    {
        try { using var t = new TerminalSession("nao-existe-asmdbg.exe", Path.GetTempPath(), 60, 8); }
        catch (System.ComponentModel.Win32Exception e) when (e.NativeErrorCode == 2) { return; }
        throw new Exception("abriu um programa que nao existe");
    }
}
