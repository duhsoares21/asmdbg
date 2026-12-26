using System.Diagnostics;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>"Sobre o asmdbg" (menu ☰): versao da UI e do nucleo, ferramentas baixadas e licencas.</summary>
public sealed class AboutDialog : Form
{
    private readonly DocView _text = new() { Dock = DockStyle.Fill };

    /// <summary>status = resposta do tools_status (null = ainda nao consultado).</summary>
    public AboutDialog(string uiVersion, string? coreVersion, JsonObject? status, string? license = null)
    {
        Text = "Sobre o asmdbg";
        FormBorderStyle = FormBorderStyle.FixedDialog;
        MaximizeBox = MinimizeBox = false;
        ShowInTaskbar = false;
        StartPosition = FormStartPosition.CenterParent;
        KeyPreview = true;
        BackColor = Theme.Panel;
        ForeColor = Theme.Ink;
        Font = Theme.Ui;
        ClientSize = new Size(Theme.S(620), Theme.S(500));
        _text.SetBlocks(Blocks(uiVersion, coreVersion, status, license));

        var bar = new FlowLayoutPanel
        {
            Dock = DockStyle.Bottom, AutoSize = true, FlowDirection = FlowDirection.RightToLeft, WrapContents = false,
            BackColor = Theme.Panel, Padding = new Padding(Theme.S(12), Theme.S(8), Theme.S(12), Theme.S(12)),
        };
        var close = new NeonButton("", "Fechar");
        close.Click += (_, _) => Close();
        bar.Controls.Add(close);
        var copy = new NeonButton("⧉", "Copiar");
        copy.Click += (_, _) => Clipboard.SetText(_text.PlainText);
        bar.Controls.Add(copy);
        if (status?["toolchain_dir"]?.GetValue<string>() is { } tools)
            AddFolder(bar, "Licenças das ferramentas", Path.Combine(tools, "licenses"));
        AddFolder(bar, "Licenças do asmdbg", LicenseFolder(AppContext.BaseDirectory));
        Controls.Add(_text);
        Controls.Add(bar);
        HandleCreated += (_, _) => Theme.TitleBar(this);
        KeyDown += (_, e) => { if (e.KeyCode == Keys.Escape) Close(); };
    }

    public string PlainText => _text.PlainText;

    /// <summary>A pasta do LICENSE.md: a da instalacao ou, no clone do repositorio, a raiz dele.</summary>
    internal static string? LicenseFolder(string start)
    {
        for (var dir = new DirectoryInfo(start); dir != null; dir = dir.Parent)
            if (File.Exists(Path.Combine(dir.FullName, "LICENSE.md"))) return dir.FullName;
        return null;
    }

    private static void AddFolder(FlowLayoutPanel bar, string label, string? folder)
    {
        if (folder == null || !Directory.Exists(folder)) return;
        var button = new NeonButton("", label);
        button.Click += (_, _) => Process.Start(new ProcessStartInfo(folder) { UseShellExecute = true })?.Dispose();
        bar.Controls.Add(button);
    }

    internal static List<DocBlock> Blocks(string uiVersion, string? coreVersion, JsonObject? status, string? license = null)
    {
        var blocks = new List<DocBlock>
        {
            new("asmdbg " + uiVersion, Theme.Big, Theme.Acc2),
            new("Análise e depuração de programas em NASM e C.", Theme.Ui, Theme.Ink, SpaceBefore: 2),
            new($"Interface: {uiVersion}", Theme.Ui, Theme.Ink, SpaceBefore: 12),
            new($"Núcleo (asmdbg.exe): {coreVersion ?? "sem resposta"}", Theme.Ui, coreVersion == null ? Theme.Warn : Theme.Ink),
            new("Ferramentas baixadas pelo asmdbg", Theme.UiBold, Theme.Acc2, SpaceBefore: 14),
        };
        if (license != null) blocks.Insert(4, new DocBlock("Licença: " + license, Theme.Ui, Theme.Ink));
        // um pacote traz varias ferramentas (gcc e gdb vem do mingw): uma linha por pacote
        var packages = (status?["tools"]?.AsArray() ?? []).OfType<JsonObject>()
            .GroupBy(t => t["package"]?.GetValue<string>() ?? "?").ToList();
        if (packages.Count == 0) blocks.Add(new DocBlock("Estado ainda não consultado (abra de novo com o programa parado).", Theme.Ui, Theme.Warn));
        foreach (var package in packages)
        {
            bool installed = package.All(t => t["path"] != null);
            string tools = string.Join(", ", package.Select(t => t["tool"]?.GetValue<string>()));
            blocks.Add(new DocBlock($"{package.Key} {package.First()["version"]?.GetValue<string>()}"
                + (tools != package.Key ? $" ({tools})" : "") + (installed ? "" : ": não baixado"), Theme.Ui, installed ? Theme.Ink : Theme.Mut));
        }
        blocks.Add(new DocBlock("Licenças", Theme.UiBold, Theme.Acc2, SpaceBefore: 14));
        blocks.Add(new DocBlock("asmdbg: EULA do asmdbg (LICENSE.md, na pasta do programa).", Theme.Ui, Theme.Ink));
        blocks.Add(new DocBlock("Fontes Orbitron e JetBrains Mono: SIL Open Font License. Runtime do .NET e Windows Forms: MIT.", Theme.Ui, Theme.Ink));
        blocks.Add(new DocBlock("Ferramentas (programas separados, que o asmdbg executa): GCC, binutils e GDB sob GPL; CMake BSD-3; Ninja Apache-2.0; "
            + "NASM BSD-2. Textos e links do fonte na pasta licenses das ferramentas.", Theme.Ui, Theme.Ink));
        return blocks;
    }
}
