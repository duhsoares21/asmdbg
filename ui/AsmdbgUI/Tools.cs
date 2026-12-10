using System.ComponentModel;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>Aba Ferramentas (P1): as ferramentas do asmdbg, o que foi achado e o que falta, download.
/// Fala com o servidor (tools_status); o download roda 'asmdbg tools install' (MainForm).</summary>
public sealed class ToolsPanel : Panel
{
    public delegate Task<JsonNode?> CallFn(string cmd, object? args);

    private readonly Func<CallFn?> _call;
    private readonly NeonButton _refresh = new("↻", "Atualizar"), _install = new("⬇", "Baixar o que falta");
    public const string Title = "Ferramentas do asmdbg: MinGW-w64 GCC + GDB, CMake, Ninja, NASM";
    private readonly NeonGrid _grid = new();
    private readonly DocView _info = new();
    private readonly ToolTip _tip = Theme.MakeToolTip();
    private string _progress = "";
    private bool _installing;

    /// <summary>Pedido de download (o MainForm roda 'asmdbg tools install').</summary>
    public event Func<Task>? InstallRequested;
    public event Action<string>? Status;

    public ToolsPanel(Func<CallFn?> call)
    {
        _call = call;
        SetStyle(ControlStyles.AllPaintingInWmPaint | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint | ControlStyles.ResizeRedraw, true);
        BackColor = Theme.Panel;
        _grid.AddColumn("Ferramenta", 110);
        _grid.AddColumn("Versão", 100);
        _grid.AddColumn("Estado", 110);
        _grid.AddColumn("Caminho", 300, flex: true);
        Controls.AddRange([_refresh, _install, _grid, _info]);
        _tip.SetToolTip(_refresh, "Procurar as ferramentas de novo");
        _tip.SetToolTip(_install, "Baixar o que falta (versão e SHA256 fixos), uma vez só");
        _refresh.Click += async (_, _) => await Reload();
        _install.Click += async (_, _) => { if (InstallRequested != null && !_installing) await InstallRequested(); };
        ApplyStatus(null);
    }

    /// <summary>Ultimo tools_status recebido (null antes do primeiro).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public JsonObject? Current { get; private set; }

    public NeonGrid Grid => _grid;
    public DocView Info => _info;
    public NeonButton InstallButton => _install;

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public bool Installing { get => _installing; set { _installing = value; _install.Enabled = !value && _install.Visible; if (!value) _progress = ""; } }

    public async Task<JsonObject?> Reload(string? root = null)
    {
        var call = _call();
        if (call == null) return null;
        var st = await call("tools_status", root != null ? new { root } : null) as JsonObject;
        ApplyStatus(st);
        return st;
    }

    /// <summary>Linha de progresso do download (mostrada no quadro de baixo).</summary>
    public void SetProgress(string line)
    {
        _progress = line;
        ApplyStatus(Current);
    }

    public static string Human(long bytes) => bytes >= 1 << 20 ? $"{bytes / (1 << 20)} MB" : $"{Math.Max(1, bytes / 1024)} KB";

    public void ApplyStatus(JsonObject? st)
    {
        Current = st;
        var rows = new List<GridRow>();
        foreach (var t in st?["tools"]?.AsArray() ?? [])
        {
            if (t is not JsonObject o) continue;
            string? path = o["path"]?.GetValue<string>();
            string version = o["version"]?.GetValue<string>() ?? "";
            rows.Add(new GridRow(o["tool"]?.GetValue<string>() ?? "?", version,
                path != null ? "ok" : "falta", path ?? $"pacote {o["package"]?.GetValue<string>()}")
            { CellFore = [null, Theme.Mut, path != null ? Theme.Ok : Theme.Warn, path != null ? Theme.Dim : Theme.Warn] });
        }
        _grid.SetRows(rows);
        var missing = st?["missing_packages"]?.AsArray().Select(x => x?.GetValue<string>() ?? "").ToList() ?? [];
        long size = st?["download_size"]?.GetValue<long>() ?? 0;
        _install.Visible = missing.Count > 0;
        _install.Enabled = !_installing && missing.Count > 0;
        var blocks = new List<DocBlock>();
        if (st == null)
            blocks.Add(new DocBlock("Procurando as ferramentas…", Theme.Ui, Theme.Mut));
        else if (missing.Count == 0)
            blocks.Add(new DocBlock("Tudo pronto: compilando e depurando com as ferramentas do asmdbg.", Theme.Ui, Theme.Ok));
        else
            blocks.Add(new DocBlock($"Faltam: {string.Join(", ", missing)}. \"Baixar o que falta\" baixa {Human(size)} uma vez só " +
                "(versão e SHA256 fixos); ao compilar pela primeira vez o asmdbg também oferece o download.", Theme.Ui, Theme.Warn));
        if (_progress.Length > 0) blocks.Add(new DocBlock(_progress, Theme.Data, Theme.Acc2, SpaceBefore: 8));
        if (st != null)
        {
            blocks.Add(new DocBlock("Pasta das ferramentas: " + (st["toolchain_dir"]?.GetValue<string>() ?? "?"), Theme.UiSmall, Theme.Mut, SpaceBefore: 10));
            if (st["project"] is JsonObject proj)
            {
                string text = proj["has_cmake"]?.GetValue<bool>() == true
                    ? proj["build_dir"] != null
                        ? $"Projeto: pasta de build {proj["build_dir"]!.GetValue<string>()} " +
                          (proj["configured"]?.GetValue<bool>() == true ? "(configurada)" : "(o asmdbg configura no primeiro build)")
                        : "Projeto com CMakeLists.txt: configura quando as ferramentas estiverem prontas."
                    : "Projeto sem CMakeLists.txt: Executar roda o executável escolhido, sem compilar.";
                blocks.Add(new DocBlock(text, Theme.UiSmall, Theme.Mut, SpaceBefore: 4));
            }
            blocks.Add(new DocBlock("São programas separados que o asmdbg executa (GCC, binutils e GDB sob GPL, com o fonte linkado; " +
                "CMake BSD-3, Ninja Apache-2.0, NASM BSD-2). Licenças e links do fonte: pasta licenses/ dentro da pasta das ferramentas.",
                Theme.UiSmall, Theme.Dim, SpaceBefore: 10));
        }
        _info.SetBlocks(blocks);
        PerformLayout();
        Invalidate();
    }

    private static int BarH => Theme.S(44);

    protected override void OnLayout(LayoutEventArgs levent)
    {
        base.OnLayout(levent);
        if (_info == null) return;
        int g = Theme.S(6), y = (BarH - _refresh.Height) / 2;
        int right = Width - g;
        foreach (var b in new Control[] { _install, _refresh }.Where(c => c.Visible)) { right -= b.Width; b.Location = new Point(right, y); right -= Theme.S(6); }
        int top = BarH + 1;
        int gridH = Math.Min(Theme.S(196), Math.Max(0, (Height - top) / 2));
        _grid.Bounds = new Rectangle(0, top, Width, gridH);
        _info.Bounds = new Rectangle(0, top + gridH + 1, Width, Math.Max(0, Height - top - gridH - 1));
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        using var pen = new Pen(Theme.Line);
        g.DrawLine(pen, 0, BarH, Width, BarH);
        var sz = Theme.Measure(Title, Theme.UiSmall);
        Theme.Text(g, Title, Theme.UiSmall, Theme.Mut, Theme.S(10), (BarH - sz.Height) / 2);
        if (_grid != null) g.DrawLine(pen, 0, _grid.Bottom, Width, _grid.Bottom);
    }
}
