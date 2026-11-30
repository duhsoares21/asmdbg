using System.Diagnostics;
using System.Text.Json.Nodes;
using Microsoft.VisualBasic.FileIO;

namespace AsmdbgUI;

/// <summary>Aba Projeto: arvore do disco, criar/renomear/excluir arquivos e pastas com os editores,
/// breakpoints e a analise acompanhando.</summary>
public sealed partial class MainForm
{
    private static readonly HashSet<string> SourceExt = new(StringComparer.OrdinalIgnoreCase) { ".asm", ".nasm", ".inc", ".c", ".h" };

    private void WireProjectTree()
    {
        _project.FileActivated += async p => await Guard(() => OpenAny(p));
        _project.ContextRequested += (p, pt) => ShowProjectMenu(p, pt);
        _project.RenameRequested += BeginRename;
        _project.DeleteRequested += async p => await Guard(() => DeleteItem(p));
        _files.FileContextRequested += (p, pt) => ShowCodeFileMenu(p, pt);
    }

    /// <summary>Texto abre no editor; binario (imagem, exe, audio) abre no programa padrao do Windows.</summary>
    private async Task OpenAny(string path)
    {
        if (PathOps.LooksLikeText(path)) await OpenFile(path, 0);
        else OpenWithDefault(path);
    }

    private static void OpenWithDefault(string path) =>
        Process.Start(new ProcessStartInfo(path) { UseShellExecute = true });

    private static void ShowInExplorer(string path) =>
        Process.Start(new ProcessStartInfo("explorer.exe", $"/select,\"{path}\"") { UseShellExecute = false });

    private string RelPath(string path) =>
        _project.Root != null ? Path.GetRelativePath(_project.Root, path).Replace('\\', '/') : path;

    private static ToolStripMenuItem Item(ContextMenuStrip menu, string text, Action act, bool enabled = true, string? keys = null)
    {
        var mi = new ToolStripMenuItem(text) { Enabled = enabled };
        if (keys != null) mi.ShortcutKeyDisplayString = keys;
        mi.Click += (_, _) => act();
        menu.Items.Add(mi);
        return mi;
    }

    private static void ShowMenu(ContextMenuStrip menu, Control owner, Point at)
    {
        menu.Closed += (_, _) => owner.BeginInvoke(menu.Dispose);
        menu.Show(owner, at);
    }

    private void ShowProjectMenu(string? path, Point at)
    {
        if (_project.Root == null) return;
        string target = path ?? _project.Root;
        bool isDir = Directory.Exists(target);
        bool isRoot = ProjectTree.SamePath(target, _project.Root);
        string newIn = isDir ? target : Path.GetDirectoryName(target)!;
        var menu = Theme.MakeMenu();
        if (!isDir)
        {
            Item(menu, "Abrir", () => _ = Guard(() => OpenAny(target)));
            Item(menu, "Abrir com o programa padrão", () => OpenWithDefault(target));
            menu.Items.Add(new ToolStripSeparator());
        }
        Item(menu, "Novo arquivo…", () => BeginCreate(newIn, false));
        Item(menu, "Nova pasta…", () => BeginCreate(newIn, true));
        menu.Items.Add(new ToolStripSeparator());
        Item(menu, "Renomear", () => BeginRename(target), enabled: !isRoot, keys: "F2");
        Item(menu, "Excluir", () => _ = Guard(() => DeleteItem(target)), enabled: !isRoot, keys: "Del");
        menu.Items.Add(new ToolStripSeparator());
        Item(menu, "Copiar caminho", () => Clipboard.SetText(target));
        Item(menu, "Copiar caminho relativo", () => Clipboard.SetText(isRoot ? "." : RelPath(target)));
        Item(menu, "Mostrar no Explorer", () => ShowInExplorer(target));
        menu.Items.Add(new ToolStripSeparator());
        Item(menu, "Atualizar", () => _project.Reload());
        ShowMenu(menu, _project, at);
    }

    private void ShowCodeFileMenu(string path, Point at)
    {
        var menu = Theme.MakeMenu();
        Item(menu, "Abrir", () => _ = Guard(() => OpenFile(path, 0)));
        Item(menu, "Renomear…", () => BeginRename(path));
        Item(menu, "Excluir", () => _ = Guard(() => DeleteItem(path)));
        menu.Items.Add(new ToolStripSeparator());
        Item(menu, "Mostrar na aba Projeto", () => { _leftTabs.Select(_tabProject); _project.Reveal(path); _project.Focus(); });
        Item(menu, "Copiar caminho", () => Clipboard.SetText(path));
        Item(menu, "Mostrar no Explorer", () => ShowInExplorer(path));
        ShowMenu(menu, _files, at);
    }

    private void BeginCreate(string dir, bool isDir)
    {
        _leftTabs.Select(_tabProject);
        _project.BeginCreate(dir, isDir, name => CreateItem(dir, name, isDir));
    }

    /// <summary>Renomear sempre na aba Projeto (nome editado na propria linha).</summary>
    private void BeginRename(string path)
    {
        if (_project.Root == null || ProjectTree.SamePath(path, _project.Root)) return;
        _leftTabs.Select(_tabProject);
        _project.Reveal(path);
        _project.BeginRename(path, name => RenameItem(path, name));
    }

    private static bool AffectsCode(string path, bool isDir) =>
        isDir || SourceExt.Contains(Path.GetExtension(path))
        || Path.GetFileName(path).Equals("asmdbg.toml", StringComparison.OrdinalIgnoreCase);

    /// <summary>Cria o arquivo/pasta; devolve a mensagem de erro (a arvore mantem o nome para corrigir) ou null.</summary>
    private string? CreateItem(string dir, string name, bool isDir)
    {
        string path = Path.Combine(dir, name);
        if (File.Exists(path) || Directory.Exists(path)) return $"Já existe \"{name}\" em {RelPath(dir)}.";
        try
        {
            if (isDir) Directory.CreateDirectory(path);
            else File.WriteAllBytes(path, []);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return ex.Message; }
        Log($"[projeto] criado: {RelPath(path)}");
        _ = Guard(async () =>
        {
            await AfterDiskChange(!isDir && AffectsCode(path, false));
            _project.Reveal(path);
            if (!isDir) await OpenFile(path, 0);
        });
        return null;
    }

    private string? RenameItem(string path, string name)
    {
        string newPath = Path.Combine(Path.GetDirectoryName(path)!, name);
        bool isDir = Directory.Exists(path);
        bool caseOnly = string.Equals(path, newPath, StringComparison.OrdinalIgnoreCase);
        if (!caseOnly && (File.Exists(newPath) || Directory.Exists(newPath))) return $"Já existe \"{name}\" nessa pasta.";
        try
        {
            if (isDir && caseOnly)
            {
                // Directory.Move recusa mudar so maiusculas/minusculas: passa por um nome temporario
                string tmp = newPath + ".asmdbg-tmp-" + Environment.ProcessId;
                Directory.Move(path, tmp);
                Directory.Move(tmp, newPath);
            }
            else if (isDir) Directory.Move(path, newPath);
            else File.Move(path, newPath);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException) { return ex.Message; }
        Log($"[projeto] renomeado: {RelPath(path)} → {RelPath(newPath)}");
        _ = Guard(async () =>
        {
            await RemapAfterMove(path, newPath);
            WarnCMakeList(path, newPath);
            await AfterDiskChange(AffectsCode(path, isDir) || AffectsCode(newPath, isDir));
            _project.Reveal(newPath);
        });
        return null;
    }

    /// <summary>Editores, breakpoints e estado de arquivo passam para o caminho novo.</summary>
    private async Task RemapAfterMove(string from, string to)
    {
        foreach (var (path, ed) in _editors.ToArray())
        {
            if (PathOps.Remap(path, from, to) is not string np) continue;
            _editors.Remove(path);
            _editors[np] = ed;
            ed.View.Rename(np);
            ed.Page.Text = Path.GetFileName(np) + (ed.View.IsDirty ? " *" : "");
            ed.Page.Tip = np;
            _editorTabs.Refresh(ed.Page);
            if (_fileStates.Remove(path, out var st)) _fileStates[np] = st;
        }
        if (_curFile != null && PathOps.Remap(_curFile, from, to) is string cur) _curFile = cur;
        if (_backend != null)
            foreach (var ((p, line), id) in _bpIds.ToArray())
            {
                if (PathOps.Remap(p, from, to) is not string np) continue;
                _bpIds.Remove((p, line));
                await _backend.Call("break_del", new { id });
                var res = await _backend.Call("break_set", new { file = np, line }) as JsonObject;
                if (res?["id"] != null) _bpIds[(np, line)] = res["id"]!.GetValue<string>();
            }
        UpdateCodeHeader();
    }

    private async Task DeleteItem(string path)
    {
        if (_project.Root != null && ProjectTree.SamePath(path, _project.Root)) return;
        bool isDir = Directory.Exists(path);
        if (!isDir && !File.Exists(path)) { _project.Reload(); return; }
        var open = _editors.Where(kv => PathOps.IsUnder(kv.Key, path)).ToList();
        int dirty = open.Count(kv => kv.Value.View.IsDirty);
        string what = isDir ? $"a pasta \"{RelPath(path)}\" e tudo o que está dentro dela" : $"o arquivo \"{RelPath(path)}\"";
        string msg = $"Mover {what} para a Lixeira?";
        if (dirty > 0) msg += $"{Environment.NewLine}{Environment.NewLine}{dirty} arquivo(s) aberto(s) com alterações não salvas serão fechados sem salvar.";
        if (MessageBox.Show(this, msg, "Excluir", MessageBoxButtons.YesNo, MessageBoxIcon.Warning, MessageBoxDefaultButton.Button2) != DialogResult.Yes) return;
        try
        {
            if (isDir) FileSystem.DeleteDirectory(path, UIOption.OnlyErrorDialogs, RecycleOption.SendToRecycleBin);
            else FileSystem.DeleteFile(path, UIOption.OnlyErrorDialogs, RecycleOption.SendToRecycleBin);
        }
        catch (OperationCanceledException) { return; }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
        {
            MessageBox.Show(this, ex.Message, "Excluir", MessageBoxButtons.OK, MessageBoxIcon.Warning);
            return;
        }
        Log($"[projeto] movido para a Lixeira: {RelPath(path)}");
        foreach (var (p, ed) in open)
        {
            _editors.Remove(p);
            _editorTabs.Remove(ed.Page);
            ed.View.Dispose();
            _fileStates.Remove(p);
        }
        if (_backend != null)
            foreach (var ((p, line), id) in _bpIds.ToArray())
            {
                if (!PathOps.IsUnder(p, path)) continue;
                _bpIds.Remove((p, line));
                await _backend.Call("break_del", new { id });
            }
        UpdateCodeHeader();
        WarnCMakeList(path, null);
        await AfterDiskChange(AffectsCode(path, isDir));
    }

    /// <summary>Arvore relida; se mexeu em codigo, o projeto e recarregado (lista de fontes) e reanalisado.</summary>
    private async Task AfterDiskChange(bool code)
    {
        _project.Reload();
        if (!code || _backend == null || _root == null) return;
        var res = await _backend.Call("reload") as JsonObject;
        if (res != null) ApplyProjectInfo(res);
        await RunCheck();
    }

    /// <summary>CMakeLists.txt ou asmdbg.toml com lista fixa de fontes ainda cita o caminho antigo: avisa
    /// (a lista e do dev; o asmdbg nao reescreve esses arquivos).</summary>
    private void WarnCMakeList(string oldPath, string? newPath)
    {
        if (_root == null || Directory.Exists(newPath ?? "") || !SourceExt.Contains(Path.GetExtension(oldPath))) return;
        string rel = Path.GetRelativePath(_root, oldPath).Replace('\\', '/');
        string what = newPath == null ? "foi excluído" : $"agora é {Path.GetRelativePath(_root, newPath).Replace('\\', '/')}";
        foreach (string list in new[] { "CMakeLists.txt", "asmdbg.toml" })
        {
            string file = Path.Combine(_root, list);
            if (!File.Exists(file) || !File.ReadAllText(file).Contains(rel, StringComparison.Ordinal)) continue;
            Log($"[projeto] atenção: {list} ainda cita {rel}, que {what}; atualize a lista de fontes.");
            _toast.Show($"{list.ToUpperInvariant()} AINDA CITA {rel.ToUpperInvariant()}", 3600);
        }
    }
}
