using System.Text.RegularExpressions;

namespace AsmdbgUI;

/// <summary>Papel de um pedaco do texto; a cor de cada um fica no CodeView.</summary>
public enum SyntaxKind { Text, Comment, String, Number, Keyword, Key, Directive, Heading, Bracket }

public readonly record struct SyntaxToken(int Index, int Length, SyntaxKind Kind);

/// <summary>Como o editor acha os blocos que podem ser recolhidos.</summary>
public enum FoldStyle { None, Braces, Indent, Asm }

/// <summary>Trecho que pode atravessar linhas (comentario de bloco, texto entre aspas triplas...).</summary>
public sealed record SyntaxRegion(string Open, string Close, SyntaxKind Kind, bool Escapes = false);

/// <summary>Linguagem conhecida pelo editor: cor de sintaxe por linha (com o estado que passa para a linha seguinte),
/// marca de comentario e tipo de recolhimento. E so leitura de texto: nao entende o programa.</summary>
public sealed class Language(string name)
{
    private enum KeyStyle { None, Yaml, Assignment, Json, Target }

    public string Name { get; } = name;
    public FoldStyle Fold { get; private init; }
    public string[] LineComments { get; private init; } = [];
    public SyntaxRegion[] Regions { get; private init; } = [];
    private HashSet<string> Keywords { get; init; } = [];
    /// <summary>Aspas de texto numa linha so.</summary>
    private string Quotes { get; init; } = "\"'";
    /// <summary>A barra invertida protege a aspa seguinte.</summary>
    private bool Escapes { get; init; } = true;
    /// <summary>' so abre um caractere ('x', '\n'): em Rust, 'a tambem e um lifetime.</summary>
    private bool CharOnly { get; init; }
    /// <summary>Comentario e aspas so valem no comeco de uma palavra (a#b e don't sao texto).</summary>
    private bool WordBoundary { get; init; }
    /// <summary>Caracteres que, no comeco de uma palavra, a marcam como diretiva (#include, @decorador, $variavel).</summary>
    private string DirectiveMarks { get; init; } = "";
    private string ExtraWordChars { get; init; } = "";
    private bool RegexLiterals { get; init; }
    private KeyStyle Keys { get; init; }
    private Func<string, int, List<SyntaxToken>, int>? Custom { get; init; }

    /// <summary>Tokens de uma linha, em ordem e cobrindo tudo o que nao e espaco. `state` e o devolvido pela linha
    /// anterior (0 no comeco do arquivo); devolve o da linha seguinte.</summary>
    public int Lex(string line, int state, List<SyntaxToken> tokens) => Custom?.Invoke(line, state, tokens) ?? LexCode(line, state, tokens);

    // ───────────────────────── codigo ─────────────────────────
    private int LexCode(string s, int state, List<SyntaxToken> tokens)
    {
        int i;
        if (state > 0)
        {
            var open = Regions[state - 1];
            i = CloseOf(s, 0, open);
            Add(tokens, 0, i < 0 ? s.Length : i, open.Kind);
            if (i < 0) return state;
        }
        else i = LexLineStart(s, tokens);
        while (i < s.Length)
        {
            char c = s[i];
            if (char.IsWhiteSpace(c)) { i++; continue; }
            int region = RegionAt(s, i);
            if (region > 0)
            {
                var open = Regions[region - 1];
                int end = CloseOf(s, i + open.Open.Length, open);
                Add(tokens, i, (end < 0 ? s.Length : end) - i, open.Kind);
                if (end < 0) return region;
                i = end;
                continue;
            }
            bool boundary = !WordBoundary || i == 0 || !IsWord(s[i - 1]);
            if (LineComments.Any(m => StartsWith(s, i, m)) && (!WordBoundary || i == 0 || char.IsWhiteSpace(s[i - 1]) || s[i - 1] == ';'))
            {
                Add(tokens, i, s.Length - i, SyntaxKind.Comment);
                return 0;
            }
            int start = i;
            if (Quotes.Contains(c) && boundary && QuoteEnd(s, i) is int quoteEnd and > 0)
            {
                i = quoteEnd;
                bool key = Keys == KeyStyle.Json && s.AsSpan(i).TrimStart().StartsWith(":");
                Add(tokens, start, i - start, key ? SyntaxKind.Key : SyntaxKind.String);
            }
            else if (RegexLiterals && c == '/' && RegexEnd(s, i) is int regexEnd and > 0)
            {
                i = regexEnd;
                Add(tokens, start, i - start, SyntaxKind.String);
            }
            else if (char.IsAsciiDigit(c))
            {
                while (i < s.Length && (IsWord(s[i]) || s[i] == '.' && !StartsWith(s, i, "..")
                    || s[i] == '\'' && i + 1 < s.Length && char.IsAsciiHexDigit(s[i + 1]) && !WordBoundary && Quotes.Contains('\'') && ClosesNumberGroup(s, i))) i++;
                Add(tokens, start, i - start, SyntaxKind.Number);
            }
            else if (DirectiveMarks.Contains(c))
            {
                i++;
                while (i < s.Length && (IsWord(s[i]) || ExtraWordChars.Contains(s[i]))) i++;
                Add(tokens, start, i - start, SyntaxKind.Directive);
            }
            else if (IsWord(c))
            {
                while (i < s.Length && (IsWord(s[i]) || ExtraWordChars.Contains(s[i]))) i++;
                Add(tokens, start, i - start, Keywords.Contains(s[start..i]) ? SyntaxKind.Keyword : SyntaxKind.Text);
            }
            else i = AddSymbol(s, i, tokens);
        }
        return 0;
    }

    /// <summary>1'000'000 (C e C++): a aspa entre digitos so separa se nao ha outra que faca dela um 'texto'.</summary>
    private static bool ClosesNumberGroup(string s, int at)
    {
        int digits = 0;
        for (int i = at + 1; i < s.Length && char.IsAsciiHexDigit(s[i]); i++) digits++;
        return digits >= 2;
    }

    private static bool IsWord(char c) => char.IsLetterOrDigit(c) || c == '_';

    private static bool StartsWith(string s, int at, string what) => string.CompareOrdinal(s, at, what, 0, what.Length) == 0;

    private static void Add(List<SyntaxToken> tokens, int index, int length, SyntaxKind kind)
    {
        if (length > 0) tokens.Add(new SyntaxToken(index, length, kind));
    }

    /// <summary>Um simbolo solto (emoji ocupa dois `char`, que nao podem ser separados).</summary>
    private static int AddSymbol(string s, int i, List<SyntaxToken> tokens)
    {
        int n = char.IsSurrogatePair(s, i) ? 2 : 1;
        Add(tokens, i, n, s[i] is '[' or ']' ? SyntaxKind.Bracket : SyntaxKind.Text);
        return i + n;
    }

    /// <summary>Texto comum, uma palavra por token.</summary>
    private static void AddWords(string s, int from, int to, List<SyntaxToken> tokens, SyntaxKind kind = SyntaxKind.Text)
    {
        while (from < to)
        {
            if (char.IsWhiteSpace(s[from])) { from++; continue; }
            int start = from;
            while (from < to && !char.IsWhiteSpace(s[from])) from++;
            Add(tokens, start, from - start, kind);
        }
    }

    private int RegionAt(string s, int i)
    {
        for (int k = 0; k < Regions.Length; k++) if (StartsWith(s, i, Regions[k].Open)) return k + 1;
        return 0;
    }

    /// <summary>Posicao depois do fechamento do trecho, ou -1 se ele continua na linha seguinte.</summary>
    private static int CloseOf(string s, int from, SyntaxRegion region)
    {
        for (int i = from; i < s.Length; i++)
        {
            if (region.Escapes && s[i] == '\\') { i++; continue; }
            if (StartsWith(s, i, region.Close)) return i + region.Close.Length;
        }
        return -1;
    }

    /// <summary>Posicao depois da aspa que fecha (sem ela, o fim da linha); 0 = a aspa em `i` nao abre um texto.</summary>
    private int QuoteEnd(string s, int i)
    {
        char q = s[i];
        for (int k = i + 1; k < s.Length; k++)
        {
            if (Escapes && s[k] == '\\') { k++; continue; }
            if (s[k] != q) continue;
            return CharOnly && q == '\'' && k > i + 2 && s[i + 1] != '\\' && !char.IsSurrogate(s[i + 1]) ? 0 : k + 1;
        }
        return CharOnly && q == '\'' || WordBoundary ? 0 : s.Length;
    }

    /// <summary>/padrao/ do JavaScript: so onde uma divisao nao caberia.</summary>
    private static int RegexEnd(string s, int i)
    {
        int p = i - 1;
        while (p >= 0 && char.IsWhiteSpace(s[p])) p--;
        if (p >= 0 && !"(,=:[!&|?{};+".Contains(s[p])) return 0;
        bool set = false;
        for (int k = i + 1; k < s.Length; k++)
        {
            if (s[k] == '\\') k++;
            else if (s[k] == '[') set = true;
            else if (s[k] == ']') set = false;
            else if (s[k] == '/' && !set)
            {
                k++;
                while (k < s.Length && char.IsAsciiLetter(s[k])) k++;
                return k;
            }
        }
        return 0;
    }

    private static readonly Regex YamlKey = new("""^\s*(?:- +)*(?<k>"[^"]*"|'[^']*'|[^\s#:\-"'\[\]{}&*!|>%@,][^#:]*?)\s*:(?=\s|$)""", RegexOptions.Compiled);
    private static readonly Regex AssignmentKey = new("""^\s*(?<k>[\w.\-" ]*[\w"])\s*=""", RegexOptions.Compiled);
    private static readonly Regex Section = new("""^\s*(?<k>\[\[?[^\[\]"=,]+\]\]?)\s*(?=[#;]|$)""", RegexOptions.Compiled);
    private static readonly Regex Target = new(@"^(?<k>[^\s:#=][^:#=]*):(?!=)", RegexOptions.Compiled);

    /// <summary>Chave no comeco da linha (YAML, TOML, INI, alvo do make); devolve onde o resto comeca.</summary>
    private int LexLineStart(string s, List<SyntaxToken> tokens)
    {
        var kind = SyntaxKind.Key;
        Match? m = null;
        switch (Keys)
        {
            case KeyStyle.Yaml: m = YamlKey.Match(s); break;
            case KeyStyle.Target: m = Target.Match(s); break;
            case KeyStyle.Assignment:
                m = Section.Match(s);
                if (m.Success) kind = SyntaxKind.Directive;
                else m = AssignmentKey.Match(s);
                break;
        }
        if (m is not { Success: true }) return 0;
        var k = m.Groups["k"];
        AddWords(s, 0, k.Index, tokens);
        Add(tokens, k.Index, k.Length, kind);
        return k.Index + k.Length;
    }

    // ───────────────────────── HTML/XML ─────────────────────────
    private const int InComment = 1, InTag = 2, InDoubleQuotes = 3, InSingleQuotes = 4;

    private static int LexMarkup(string s, int state, List<SyntaxToken> tokens)
    {
        int i = 0;
        bool name = false; // o proximo nome e o do elemento
        while (i < s.Length)
        {
            int start = i;
            if (state is InComment or InDoubleQuotes or InSingleQuotes)
            {
                string close = state == InComment ? "-->" : state == InDoubleQuotes ? "\"" : "'";
                int at = s.IndexOf(close, i, StringComparison.Ordinal);
                i = at < 0 ? s.Length : at + close.Length;
                Add(tokens, start, i - start, state == InComment ? SyntaxKind.Comment : SyntaxKind.String);
                if (at < 0) return state;
                state = state == InComment ? 0 : InTag;
                continue;
            }
            char c = s[i];
            if (char.IsWhiteSpace(c)) { i++; continue; }
            if (state == 0)
            {
                if (StartsWith(s, i, "<!--")) { state = InComment; continue; }
                if (c == '<' && i + 1 < s.Length && (char.IsLetter(s[i + 1]) || s[i + 1] is '/' or '!' or '?'))
                {
                    i += s[i + 1] is '/' or '!' or '?' ? 2 : 1;
                    Add(tokens, start, i - start, SyntaxKind.Bracket);
                    (state, name) = (InTag, true);
                    continue;
                }
                i++;
                while (i < s.Length && s[i] != '<' && !char.IsWhiteSpace(s[i])) i++;
                Add(tokens, start, i - start, SyntaxKind.Text);
            }
            else if (c is '"' or '\'')
            {
                i++;
                int at = s.IndexOf(c, i);
                Add(tokens, start, (at < 0 ? s.Length : at + 1) - start, SyntaxKind.String);
                if (at < 0) return c == '"' ? InDoubleQuotes : InSingleQuotes;
                i = at + 1;
            }
            else if (c == '>' || c is '/' or '?' && i + 1 < s.Length && s[i + 1] == '>')
            {
                i += c == '>' ? 1 : 2;
                Add(tokens, start, i - start, SyntaxKind.Bracket);
                state = 0;
            }
            else if (IsWord(c))
            {
                while (i < s.Length && (IsWord(s[i]) || s[i] is '-' or ':' or '.')) i++;
                Add(tokens, start, i - start, name ? SyntaxKind.Keyword : SyntaxKind.Key);
                name = false;
            }
            else i = AddSymbol(s, i, tokens);
        }
        return state;
    }

    // ───────────────────────── Markdown ─────────────────────────
    private static readonly Regex Heading = new(@"^ {0,3}#{1,6}(\s|$)", RegexOptions.Compiled);
    private static readonly Regex ListMark = new(@"^\s*([-*+]|\d+[.)])(?=\s)", RegexOptions.Compiled);

    private static int LexMarkdown(string s, int state, List<SyntaxToken> tokens)
    {
        string t = s.TrimStart();
        string fence = state == 2 ? "~~~" : "```";
        if (state > 0)
        {
            AddWords(s, 0, s.Length, tokens, SyntaxKind.String);
            return t.StartsWith(fence, StringComparison.Ordinal) ? 0 : state;
        }
        if (t.StartsWith("```", StringComparison.Ordinal) || t.StartsWith("~~~", StringComparison.Ordinal))
        {
            AddWords(s, 0, s.Length, tokens, SyntaxKind.String);
            return t[0] == '~' ? 2 : t.IndexOf("```", 3, StringComparison.Ordinal) > 0 ? 0 : 1; // ```assim``` e codigo na linha
        }
        if (Heading.IsMatch(s)) { AddWords(s, 0, s.Length, tokens, SyntaxKind.Heading); return 0; }
        if (t.StartsWith('>')) { AddWords(s, 0, s.Length, tokens, SyntaxKind.Comment); return 0; }
        int i = 0;
        if (ListMark.Match(s) is { Success: true } mark)
        {
            AddWords(s, 0, mark.Length, tokens, SyntaxKind.Directive);
            i = mark.Length;
        }
        while (i < s.Length)
        {
            int open = s.IndexOf('`', i);
            int close = open < 0 ? -1 : s.IndexOf('`', open + 1);
            AddWords(s, i, close < 0 ? s.Length : open, tokens);
            if (close < 0) break;
            Add(tokens, open, close + 1 - open, SyntaxKind.String);
            i = close + 1;
        }
        return 0;
    }

    // ───────────────────────── tabela ─────────────────────────
    private static HashSet<string> Words(string words, bool ignoreCase = false) =>
        new(words.Split(' ', StringSplitOptions.RemoveEmptyEntries), ignoreCase ? StringComparer.OrdinalIgnoreCase : StringComparer.Ordinal);

    private static readonly SyntaxRegion CBlock = new("/*", "*/", SyntaxKind.Comment);
    private static readonly SyntaxRegion Triple = new("\"\"\"", "\"\"\"", SyntaxKind.String, Escapes: true);
    private static readonly SyntaxRegion TripleSingle = new("'''", "'''", SyntaxKind.String, Escapes: true);

    private const string CWords = "auto bool break case char const constexpr continue default do double else enum extern false float for goto if inline int long "
        + "nullptr register restrict return short signed sizeof static static_assert struct switch thread_local true typedef typeof union unsigned void volatile while "
        + "size_t ssize_t ptrdiff_t intptr_t uintptr_t int8_t int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t NULL";

    /// <summary>NASM: tem a cor propria do asmdbg (CodeView.Colorize).</summary>
    public static readonly Language Asm = new("NASM") { LineComments = [";"], Fold = FoldStyle.Asm };
    public static readonly Language Plain = new("Texto") { Custom = static (s, _, tokens) => { AddWords(s, 0, s.Length, tokens); return 0; } };
    public static readonly Language C = new("C")
    {
        LineComments = ["//"], Regions = [CBlock], DirectiveMarks = "#", Fold = FoldStyle.Braces, Keywords = Words(CWords),
    };

    private static Language Braces(string name, string words, string marks = "", SyntaxRegion[]? regions = null, bool charOnly = false, string quotes = "\"'") => new(name)
    {
        LineComments = ["//"], Regions = [CBlock, .. regions ?? []], DirectiveMarks = marks, Fold = FoldStyle.Braces, Keywords = Words(words), CharOnly = charOnly, Quotes = quotes,
    };

    private static Language Script(string name, string words) => new(name)
    {
        LineComments = ["//"], Regions = [CBlock, new("`", "`", SyntaxKind.String, Escapes: true)], DirectiveMarks = "@#", ExtraWordChars = "$",
        Fold = FoldStyle.Braces, RegexLiterals = true, Keywords = Words(words),
    };

    private static Language Hash(string name, string words, FoldStyle fold = FoldStyle.Indent, string marks = "", SyntaxRegion[]? regions = null, bool boundary = false, bool ignoreCase = false) => new(name)
    {
        LineComments = ["#"], Regions = regions ?? [], DirectiveMarks = marks, Fold = fold, Keywords = Words(words, ignoreCase), WordBoundary = boundary,
    };

    private static Language Style(string name, string[] lineComments) => new(name)
    {
        LineComments = lineComments, Regions = [CBlock], DirectiveMarks = "@#$", ExtraWordChars = "-", Fold = FoldStyle.Braces, Keywords = Words("important not from to and only screen"),
    };

    private static Language Markup(string name) => new(name) { Regions = [new("<!--", "-->", SyntaxKind.Comment)], Fold = FoldStyle.Indent, Custom = LexMarkup };

    private const string JsWords = "as async await break case catch class const continue debugger default delete do else export extends false finally for from function get if "
        + "import in instanceof let new null of return set static super switch this throw true try typeof undefined var void while with yield";

    private static readonly (Language Language, string Names)[] Table =
    [
        (Asm, ".asm .nasm .inc .s"),
        (C, ".c .h"),
        (Plain, ".txt .log .csv .tsv"),
        (Braces("C++", CWords + " alignas alignof and catch char16_t char32_t char8_t class co_await co_return co_yield concept consteval constinit const_cast decltype delete "
            + "dynamic_cast explicit export final friend import module mutable namespace new noexcept not operator or override private protected public reinterpret_cast requires "
            + "static_cast template this throw try typeid typename using virtual wchar_t", "#"), ".cpp .cc .cxx .hpp .hh .hxx .ipp .ino"),
        (Braces("C#", "abstract as async await base bool break byte case catch char checked class const continue decimal default delegate do double else enum event explicit extern false "
            + "finally fixed float for foreach get global goto if implicit in init int interface internal is lock long nameof namespace new null object operator out override params private "
            + "protected public readonly record ref required return sbyte sealed set short sizeof stackalloc static string struct switch this throw true try typeof uint ulong unchecked "
            + "unsafe ushort using var virtual void volatile when where while with yield", "#",
            [new("\"\"\"", "\"\"\"", SyntaxKind.String), new("$@\"", "\"", SyntaxKind.String), new("@\"", "\"", SyntaxKind.String)]), ".cs .csx"),
        (Braces("Java", "abstract assert boolean break byte case catch char class const continue default do double else enum extends false final finally float for goto if implements import "
            + "instanceof int interface long native new null package permits private protected public record return sealed short static strictfp super switch synchronized this throw throws "
            + "transient true try var void volatile while yield", "@", [Triple]), ".java"),
        (Braces("Kotlin", "abstract as break by catch class companion const constructor continue crossinline data do else enum false final finally for fun get if import in init inline inner "
            + "interface internal is lateinit null object open operator out override package private protected public reified return sealed set super suspend this throw true try typealias "
            + "val var vararg when where while", "@", [Triple]), ".kt .kts"),
        (Braces("Swift", "actor any as associatedtype async await break case catch class continue default defer deinit do else enum extension fallthrough false fileprivate for func guard if "
            + "import in init inout internal is let nil open operator override private protocol public repeat rethrows return self Self some static struct subscript super switch throw throws "
            + "true try typealias var weak where while", "@#", [Triple], quotes: "\""), ".swift"),
        (Braces("Dart", "abstract as assert async await base break case catch class const continue default do dynamic else enum export extends extension external factory false final finally "
            + "for get if implements import in interface is late library mixin new null on operator part required rethrow return sealed set static super switch this throw true try typedef "
            + "var void when while with yield bool double int num String", "@", [Triple, TripleSingle]), ".dart"),
        (Braces("Go", "any bool break byte case chan complex128 complex64 const continue default defer else error fallthrough false float32 float64 for func go goto if import int int16 int32 "
            + "int64 int8 interface iota map nil package range return rune select string struct switch true type uint uint16 uint32 uint64 uint8 uintptr var", "",
            [new("`", "`", SyntaxKind.String)]), ".go"),
        (Braces("Rust", "as async await bool box break char const continue crate dyn else enum extern f32 f64 false fn for i128 i16 i32 i64 i8 if impl in isize let loop match mod move mut "
            + "pub ref return self Self static str struct super trait true type u128 u16 u32 u64 u8 union unsafe use usize where while", "",
            [new("r#\"", "\"#", SyntaxKind.String)], charOnly: true), ".rs"),
        (Braces("Zig", "align allowzero and anyerror anyframe anytype asm break callconv catch comptime const continue defer else enum errdefer error export extern false fn for if inline "
            + "linksection noalias noinline null opaque or orelse packed pub resume return struct suspend switch test threadlocal true try undefined union unreachable usingnamespace var "
            + "void volatile while bool u8 u16 u32 u64 usize i8 i16 i32 i64 isize f32 f64 type", "@"), ".zig"),
        (Braces("GLSL/HLSL", CWords + " attribute buffer cbuffer discard flat float2 float3 float4 float4x4 in inout layout mat2 mat3 mat4 out precision sampler2D texture2D uniform varying "
            + "vec2 vec3 vec4 ivec2 ivec3 ivec4", "#"), ".glsl .vert .frag .comp .hlsl .fx"),
        (Script("JavaScript", JsWords), ".js .mjs .cjs .jsx"),
        (Script("TypeScript", JsWords + " abstract any asserts bigint boolean declare enum implements infer interface is keyof namespace never number object override private protected "
            + "public readonly satisfies string symbol type unique unknown"), ".ts .mts .cts .tsx"),
        (new Language("PHP") { LineComments = ["//", "#"], Regions = [CBlock], DirectiveMarks = "$", Fold = FoldStyle.Braces,
            Keywords = Words("abstract and array as bool break callable case catch class clone const continue declare default do echo else elseif empty endfor endforeach endif endswitch "
            + "endwhile enum extends false final finally float fn for foreach function global goto if implements include include_once instanceof insteadof int interface isset list match "
            + "mixed namespace new null or print private protected public readonly require require_once return self static string switch this throw trait true try unset use var void while "
            + "yield", ignoreCase: true) }, ".php"),
        (Hash("Python", "False None True and as assert async await break case class continue def del elif else except finally for from global if import in is lambda match nonlocal not or "
            + "pass raise return self try while with yield", marks: "@", regions: [Triple, TripleSingle]), ".py .pyw .pyi"),
        (Hash("Ruby", "alias and begin break case class def defined? do else elsif end ensure false for if in module next nil not or redo rescue retry return self super then true undef "
            + "unless until when while yield require require_relative attr_accessor attr_reader", marks: "@$", regions: [new("=begin", "=end", SyntaxKind.Comment)]), ".rb .rake Rakefile Gemfile"),
        (Hash("Shell", "case do done elif else esac export fi for function if in local readonly return select set shift source then until while echo exit", marks: "$", boundary: true),
            ".sh .bash .zsh .bashrc .profile .bash_profile"),
        (Hash("PowerShell", "begin break catch class continue data do dynamicparam else elseif end enum exit filter finally for foreach from function if in param process return switch throw "
            + "trap try until using while", FoldStyle.Braces, "$", [new("<#", "#>", SyntaxKind.Comment), new("@\"", "\"@", SyntaxKind.String), new("@'", "'@", SyntaxKind.String)],
            ignoreCase: true), ".ps1 .psm1 .psd1"),
        (Hash("CMake", "add_compile_options add_custom_command add_custom_target add_executable add_library add_subdirectory add_test cmake_minimum_required else elseif enable_language "
            + "endforeach endfunction endif endmacro endwhile execute_process file find_library find_package find_path find_program foreach function get_filename_component if include "
            + "include_directories install link_directories link_libraries list macro message option project return set set_property set_target_properties string target_compile_definitions "
            + "target_compile_features target_compile_options target_include_directories target_link_libraries target_link_options target_sources unset while "
            + "PUBLIC PRIVATE INTERFACE REQUIRED ON OFF TRUE FALSE NOT AND OR STREQUAL MATCHES EXISTS DEFINED", marks: "$"), ".cmake CMakeLists.txt"),
        (new Language("Makefile") { LineComments = ["#"], DirectiveMarks = "$.", Fold = FoldStyle.Indent, Keys = KeyStyle.Target, WordBoundary = true,
            Keywords = Words("define else endef endif export ifdef ifeq ifndef ifneq include override unexport") }, ".mk .mak Makefile GNUmakefile"),
        (Hash("Dockerfile", "ADD ARG AS CMD COPY ENTRYPOINT ENV EXPOSE FROM HEALTHCHECK LABEL ONBUILD RUN SHELL STOPSIGNAL USER VOLUME WORKDIR", FoldStyle.None, "$", boundary: true),
            ".dockerfile Dockerfile Containerfile"),
        (new Language("Batch") { LineComments = ["rem ", "REM ", "Rem ", "::"], Quotes = "\"", Escapes = false, DirectiveMarks = "%:", WordBoundary = true,
            Keywords = Words("call cd cls copy defined del do echo else endlocal errorlevel exist exit for goto if in md mkdir move not off on pause popd pushd rd ren rmdir set setlocal "
            + "shift start title", ignoreCase: true) }, ".bat .cmd"),
        (new Language("Lua") { LineComments = ["--"], Fold = FoldStyle.Indent,
            Regions = [new("--[[", "]]", SyntaxKind.Comment), new("[[", "]]", SyntaxKind.String)],
            Keywords = Words("and break do else elseif end false for function goto if in local nil not or repeat return then true until while") }, ".lua"),
        (new Language("SQL") { LineComments = ["--"], Regions = [CBlock], Escapes = false,
            Keywords = Words("add all alter and as asc begin between bigint blob by cascade case char check column commit constraint create cross database date decimal default delete desc "
            + "distinct drop else end exists false foreign from full function grant group having if in index inner insert int integer into is join key left like limit not null numeric "
            + "offset on or order outer over partition primary procedure real references replace returning returns revoke right rollback select set table text then timestamp transaction "
            + "trigger true truncate union unique update using values varchar view when where with", ignoreCase: true) }, ".sql"),
        (Style("CSS", []), ".css"),
        (Style("SCSS/Less", ["//"]), ".scss .sass .less"),
        (Markup("HTML"), ".html .htm .xhtml .vue .svelte"),
        (Markup("XML"), ".xml .xaml .svg .csproj .vcxproj .props .targets .resx .config .manifest .plist"),
        (new Language("JSON") { LineComments = ["//"], Regions = [CBlock], Quotes = "\"", Fold = FoldStyle.Braces, Keys = KeyStyle.Json, Keywords = Words("true false null") },
            ".json .jsonc .json5 .webmanifest .map"),
        (new Language("YAML") { LineComments = ["#"], Fold = FoldStyle.Indent, Keys = KeyStyle.Yaml, WordBoundary = true, Keywords = Words("true false null yes no on off", ignoreCase: true) },
            ".yaml .yml"),
        (new Language("TOML") { LineComments = ["#"], Regions = [Triple, TripleSingle], Keys = KeyStyle.Assignment, Keywords = Words("true false inf nan") }, ".toml Cargo.lock uv.lock poetry.lock"),
        (new Language("INI") { LineComments = ["#", ";"], Quotes = "\"", Keys = KeyStyle.Assignment, WordBoundary = true, Keywords = Words("true false yes no on off", ignoreCase: true) },
            ".ini .cfg .conf .properties .env .editorconfig .gitconfig .gitignore .gitattributes .gitmodules .dockerignore .npmrc"),
        (new Language("Markdown") { Custom = LexMarkdown }, ".md .markdown"),
    ];

    private static readonly Dictionary<string, Language> ByName = Table
        .SelectMany(t => t.Names.Split(' ').Select(n => (n, t.Language))).ToDictionary(p => p.n, p => p.Language, StringComparer.OrdinalIgnoreCase);

    public static IReadOnlyList<Language> All => Table.Select(t => t.Language).ToList();

    /// <summary>Linguagem pelo nome do arquivo (Makefile) ou pela extensao; null se nao e conhecida.</summary>
    public static Language? ForPath(string path) =>
        ByName.GetValueOrDefault(Path.GetFileName(path)) ?? ByName.GetValueOrDefault(Path.GetExtension(path));
}
