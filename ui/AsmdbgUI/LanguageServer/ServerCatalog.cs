using System.Diagnostics;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Linha de comando pronta para rodar; Origin diz de onde veio (configurado, baixado, PATH).</summary>
public sealed record ServerCommand(string File, IReadOnlyList<string> Args, string Origin);

/// <summary>O que o usuario escolheu para uma linguagem: outro comando e/ou desligado.</summary>
public sealed class ServerChoice
{
    public string Command { get; set; } = "";
    public bool Off { get; set; }
}

/// <summary>Server que o asmdbg baixa ('asmdbg servers list --json'); Path null = nao instalado.</summary>
public sealed record ServerDownload(string Key, string Version, long Size, string License, string? Path);

/// <summary>Language servers de uma linguagem (ou familia): os comandos conhecidos, em ordem de preferencia.</summary>
/// <param name="Languages">Nomes do Language.cs.</param>
/// <param name="Commands">Programa e argumentos, para procurar no PATH.</param>
/// <param name="Download">Chave do 'asmdbg servers' quando o asmdbg sabe baixar o primeiro comando.</param>
/// <param name="Install">Como instalar o que o asmdbg nao baixa.</param>
/// <param name="Snippets">So completa para quem aceita snippets (os do VS Code); os outros sem isso mandam so o nome.</param>
public sealed record ServerInfo(string Key, string[] Languages, string[] Commands, string? Download = null, string Install = "", bool Snippets = false)
{
    /// <summary>Server que so confere (diagnosticos e correcoes), alem do da linguagem.</summary>
    public bool Lint { get; init; }
    /// <summary>Arquivos com as regras do lint (sem extensao = qualquer uma).</summary>
    public string[] Configs { get; init; } = [];
    /// <summary>So liga se um dos Configs existir na pasta do arquivo ou acima, ate a pasta aberta.</summary>
    public bool NeedsConfig { get; init; }
    /// <summary>Resposta ao workspace/configuration, para o server que nao funciona sem ela.</summary>
    public Func<string, JsonObject>? Settings { get; init; }

    public string Title => string.Join(", ", Languages) + (Lint ? " · lint" : "");
    public bool IsConfig(string path) => Configs.Any(c => Path.GetFileName(path) is var name && (name.Equals(c, StringComparison.OrdinalIgnoreCase)
        || !Path.HasExtension(c.TrimStart('.')) && name.StartsWith(c + ".", StringComparison.OrdinalIgnoreCase)));
    /// <summary>Nome do programa preferido ("" se nao ha nenhum conhecido).</summary>
    public string Program => Commands.Length == 0 ? "" : Commands[0].Split(' ')[0];
}

public static class ServerCatalog
{
    private const string WebServers = "npm install -g vscode-langservers-extracted";

    /// <summary>Os argumentos sao os que cada projeto documenta para falar pela entrada e saida padrao.</summary>
    private static readonly ServerInfo[] Known =
    [
        new("c", ["C", "C++"], ["clangd"], "clangd"),
        new("csharp", ["C#"], ["csharp-ls"], Install: "dotnet tool install --global csharp-ls"),
        new("java", ["Java"], ["jdtls"], Install: "Eclipse JDT Language Server (jdtls); precisa de Java"),
        new("dart", ["Dart"], ["dart language-server --protocol=lsp"], Install: "vem com o SDK do Dart e do Flutter"),
        new("go", ["Go"], ["gopls"], Install: "go install golang.org/x/tools/gopls@latest"),
        new("rust", ["Rust"], ["rust-analyzer"], "rust-analyzer"),
        new("zig", ["Zig"], ["zls"], Install: "zls da mesma versão do Zig instalado (github.com/zigtools/zls)"),
        new("swift", ["Swift"], ["sourcekit-lsp"], Install: "vem com o toolchain do Swift"),
        new("javascript", ["JavaScript", "TypeScript"], ["typescript-language-server --stdio", "tsc --lsp --stdio"], Install: "npm install -g typescript (7 ou mais novo, que já traz o language server)"),
        new("python", ["Python"], ["pyright-langserver --stdio", "basedpyright-langserver --stdio", "pylsp"], Install: "npm install -g pyright"),
        new("php", ["PHP"], ["intelephense --stdio", "phpactor language-server"], Install: "npm install -g intelephense"),
        new("ruby", ["Ruby"], ["ruby-lsp", "solargraph stdio"], Install: "gem install ruby-lsp"),
        new("shell", ["Shell"], ["bash-language-server start"], Install: "npm install -g bash-language-server"),
        new("lua", ["Lua"], ["lua-language-server"], "lua-language-server"),
        new("cmake", ["CMake"], ["neocmakelsp stdio", "cmake-language-server"], Install: "neocmakelsp (github.com/neocmakelsp/neocmakelsp)"),
        new("html", ["HTML"], ["vscode-html-language-server --stdio"], Install: WebServers, Snippets: true),
        new("css", ["CSS", "SCSS/Less"], ["vscode-css-language-server --stdio"], Install: WebServers, Snippets: true),
        new("json", ["JSON"], ["vscode-json-language-server --stdio"], Install: WebServers, Snippets: true),
        new("yaml", ["YAML"], ["yaml-language-server --stdio"], Install: "npm install -g yaml-language-server"),
        new("toml", ["TOML"], ["taplo lsp stdio"], "taplo"),
        new("markdown", ["Markdown"], ["marksman server"], Install: "marksman (github.com/artempyanykh/marksman)"),
        new("dockerfile", ["Dockerfile"], ["docker-langserver --stdio"], Install: "npm install -g dockerfile-language-server-nodejs"),
    ];

    /// <summary>Segundo server da linguagem, so para lint.</summary>
    public static readonly IReadOnlyList<ServerInfo> Lints =
    [
        new("python-lint", ["Python"], ["ruff server"], "ruff") { Lint = true, Configs = ["ruff.toml", ".ruff.toml", "pyproject.toml"] },
        new("javascript-lint", ["JavaScript", "TypeScript"], ["vscode-eslint-language-server --stdio"], Install: WebServers + " (liga só em projeto com ESLint: eslint.config.* e o pacote eslint)")
        {
            Lint = true, NeedsConfig = true, Settings = EslintSettings,
            Configs = [.. new[] { "js", "mjs", "cjs", "ts", "mts", "cts" }.Select(e => "eslint.config." + e), ".eslintrc"],
        },
    ];

    /// <summary>O server do ESLint falha se faltar um destes valores; sao os padroes da extensao do VS Code.</summary>
    private static JsonObject EslintSettings(string root) => new()
    {
        ["validate"] = "on", ["packageManager"] = null, ["useESLintClass"] = true, ["useFlatConfig"] = null, ["experimental"] = new JsonObject(),
        ["codeAction"] = new JsonObject
        {
            ["disableRuleComment"] = new JsonObject { ["enable"] = true, ["location"] = "separateLine" }, ["showDocumentation"] = new JsonObject { ["enable"] = false },
        },
        ["codeActionOnSave"] = new JsonObject { ["mode"] = "all" }, ["format"] = false, ["quiet"] = false, ["onIgnoredFiles"] = "off", ["options"] = new JsonObject(),
        ["rulesCustomizations"] = new JsonArray(), ["run"] = "onType", ["problems"] = new JsonObject { ["shortenToSingleLine"] = false }, ["nodePath"] = null,
        ["workingDirectory"] = new JsonObject { ["mode"] = "location" }, ["workspaceFolder"] = new JsonObject { ["uri"] = Lsp.UriOf(root), ["name"] = ProjectTree.NameOf(root) },
    };

    /// <summary>As conhecidas e, no fim, as outras linguagens do editor, que so tem server com um comando configurado.</summary>
    public static readonly IReadOnlyList<ServerInfo> All =
    [
        .. Known,
        .. Language.All.Where(l => l != Language.Plain && !Known.Any(k => k.Languages.Contains(l.Name)))
            .Select(l => new ServerInfo(l.Name.ToLowerInvariant(), [l.Name], [], Install: "sem server conhecido pelo asmdbg: configure um comando")),
    ];

    /// <summary>Vue e Svelte tem a cor do HTML, mas o server de HTML nao os entende.</summary>
    public static ServerInfo? For(string path, Language language) =>
        Path.GetExtension(path).ToLowerInvariant() is ".vue" or ".svelte" ? null : All.FirstOrDefault(s => s.Languages.Contains(language.Name));

    /// <summary>Todos, com o lint logo depois do server da linguagem.</summary>
    public static IEnumerable<ServerInfo> Listed => All.SelectMany(s => Lints.Where(l => l.Languages.SequenceEqual(s.Languages)).Prepend(s));

    /// <summary>Lint do arquivo, se a pasta tem o que ele precisa.</summary>
    public static ServerInfo? LintOf(string path, Language language, string folder) =>
        Path.GetExtension(path).ToLowerInvariant() is ".vue" or ".svelte" ? null : Lints.FirstOrDefault(l => l.Languages.Contains(language.Name) && (!l.NeedsConfig || HasConfig(l, path, folder)));

    private static bool HasConfig(ServerInfo lint, string path, string folder)
    {
        for (string? dir = Path.GetDirectoryName(path); dir != null && PathOps.IsUnder(dir, folder); dir = Path.GetDirectoryName(dir))
            try { if (Directory.EnumerateFiles(dir).Any(lint.IsConfig)) return true; }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { }
        return false;
    }

    public static IEnumerable<ServerInfo> ServersOf(string path, Language language, string folder) => new[] { For(path, language), LintOf(path, language, folder) }.OfType<ServerInfo>();

    /// <summary>languageId do LSP.</summary>
    public static string LanguageId(string path, Language language) => Path.GetExtension(path).ToLowerInvariant() switch
    {
        ".jsx" => "javascriptreact",
        ".tsx" => "typescriptreact",
        ".scss" => "scss",
        ".sass" => "sass",
        ".less" => "less",
        ".jsonc" => "jsonc",
        _ => language.Name switch { "C++" => "cpp", "C#" => "csharp", "Shell" => "shellscript", "Batch" => "bat", "GLSL/HLSL" => "glsl", var n => n.ToLowerInvariant() },
    };

    // ───────────────────────── achar o programa ─────────────────────────
    /// <summary>Comando a usar: o configurado, senao o que o asmdbg baixou, senao o do PATH; null se nao ha.</summary>
    public static ServerCommand? Find(ServerInfo server, ServerChoice? choice, IReadOnlyList<ServerDownload> downloads)
    {
        if (choice is { Command.Length: > 0 }) return Parse(choice.Command, "configurado");
        if (downloads.FirstOrDefault(d => d.Key == server.Download)?.Path is { } own && File.Exists(own))
            return new ServerCommand(own, server.Commands[0].Split(' ')[1..], "baixado pelo asmdbg");
        return server.Commands.Select(c => Parse(c, "PATH")).FirstOrDefault(c => c != null && (Path.GetFileNameWithoutExtension(c.File) != "tsc" || HasNativeTypeScript(c.File)));
    }

    /// <summary>So o TypeScript 7 em diante fala LSP; um tsc mais antigo no PATH e so o compilador.</summary>
    private static bool HasNativeTypeScript(string tsc)
    {
        string dir = Path.GetDirectoryName(tsc)!;
        foreach (string package in new[] { Path.Combine(dir, @"node_modules\typescript\package.json"), Path.Combine(dir, @"..\typescript\package.json") })
            try
            {
                if (File.Exists(package)) return int.TryParse(Lsp.Text(JsonNode.Parse(File.ReadAllText(package))?["version"]).Split('.')[0], out int major) && major >= 7;
            }
            catch (Exception ex) when (ex is JsonException or IOException or UnauthorizedAccessException) { }
        return false;
    }

    /// <summary>Linha de comando com o programa achado (caminho completo ou nome no PATH); null se ele nao existe.</summary>
    public static ServerCommand? Parse(string commandLine, string origin)
    {
        var parts = ArgLine.Split(commandLine);
        return parts.Count > 0 && FindProgram(parts[0]) is { } file ? new ServerCommand(file, parts[1..], origin) : null;
    }

    private static string? FindProgram(string name)
    {
        // .ps1 e o script sem extensao que o npm tambem cria nao rodam direto
        string[] names = Path.GetExtension(name).ToLowerInvariant() is ".exe" or ".cmd" or ".bat" ? [name] : [name + ".exe", name + ".cmd", name + ".bat"];
        if (Path.IsPathFullyQualified(name)) return names.FirstOrDefault(File.Exists);
        // so nomes, e so pastas absolutas do PATH: um programa dentro da pasta aberta nunca e achado sozinho
        if (name.Contains('/') || name.Contains('\\')) return null;
        return SearchPath().Split(';').Where(Path.IsPathFullyQualified).SelectMany(dir => names.Select(n => Path.Combine(dir, n))).FirstOrDefault(File.Exists);
    }

    /// <summary>PATH deste processo mais o que esta gravado no Windows agora: quem instala um server com o asmdbg aberto nao
    /// precisa reabrir.</summary>
    public static string SearchPath()
    {
        var dirs = new List<string>();
        foreach (var target in new[] { EnvironmentVariableTarget.Process, EnvironmentVariableTarget.User, EnvironmentVariableTarget.Machine })
            foreach (string dir in (Environment.GetEnvironmentVariable("PATH", target) ?? "").Split(';', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
                if (!dirs.Contains(dir.Trim('"'), StringComparer.OrdinalIgnoreCase)) dirs.Add(dir.Trim('"'));
        return string.Join(';', dirs);
    }

    // ───────────────────────── baixados ─────────────────────────
    /// <summary>Pergunta ao asmdbg.exe quais servers ele baixa e quais ja estao instalados.</summary>
    public static async Task<IReadOnlyList<ServerDownload>> LoadDownloads()
    {
        if (Backend.FindCore() is not { } core) return [];
        try
        {
            using var proc = Process.Start(new ProcessStartInfo(core, "servers list --json")
            {
                RedirectStandardOutput = true, UseShellExecute = false, CreateNoWindow = true, StandardOutputEncoding = Encoding.UTF8,
            })!;
            string json = await proc.StandardOutput.ReadToEndAsync();
            return (JsonNode.Parse(json) as JsonArray ?? []).Select(n => new ServerDownload(Lsp.Text(n!["key"]), Lsp.Text(n["version"]),
                n["size"]?.GetValue<long>() ?? 0, Lsp.Text(n["license"]), Lsp.Text(n["path"]) is { Length: > 0 } p ? p : null)).ToList();
        }
        catch (Exception ex) when (ex is JsonException or System.ComponentModel.Win32Exception or IOException or InvalidOperationException) { return []; }
    }
}
