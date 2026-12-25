using System.Text;

namespace AsmdbgUI;

/// <summary>Modo Editor: uma pasta qualquer so para editar (arvore, abas, busca e terminal), sem compilar, depurar,
/// analisar nem gravar. O servidor nao participa; `_root` e `_program` ficam nulos.</summary>
public sealed partial class MainForm
{
    internal const string OpenEditorText = "Abrir no Modo Editor…";
    internal const string EditorModeHint = "qualquer linguagem, só edição (sem compilar nem depurar)";

    private string? _editorFolder;
    private bool EditorMode => _editorFolder != null;
    /// <summary>Pasta aberta, seja projeto ou Modo Editor.</summary>
    private string? OpenFolder => _root ?? _editorFolder;

    /// <summary>Acoes que so existem com um projeto (compilar, analisar, executar, depurar, gravar).</summary>
    private BarButton[] _projectButtons = [];
    private TabItem[] _leftItems = [], _bottomItems = [];

    private async Task OpenEditorDialog()
    {
        using var dlg = new FolderBrowserDialog { Description = "Abrir no Modo Editor: " + EditorModeHint, UseDescriptionForTitle = true };
        if (dlg.ShowDialog(this) == DialogResult.OK) await OpenInEditorMode(dlg.SelectedPath);
    }

    private async Task OpenInEditorMode(string folder)
    {
        if (_flowRecording) { Announce("pare a gravação antes de abrir outra pasta"); return; }
        if (_busy && _run != RunState.Running) { Announce("espere a compilação terminar antes de abrir outra pasta"); return; }
        if (!ConfirmUnsaved(_editors.ToList(), "Abrir outra pasta")) return;
        if (_root != null || _program != null)
        {
            // o depurador do projeto anterior seguraria o executavel
            try { await ReleaseProgram(); }
            catch (BackendException ex) { Log("[asmdbg] " + ex.Message); }
        }
        ClearEditors();
        _editorFolder = Path.TrimEndingDirectorySeparator(Path.GetFullPath(folder));
        _root = _program = _target = _comOutput = null;
        _projectFiles.Clear();
        _functionList.Clear();
        _files.SetFiles([]);
        _functions.SetRows([]);
        ApplyCheckResult(null);
        StartLanguageServers(_editorFolder);
        _buildDiags = [];
        ShowBuildDiagnostics();
        ApplyMode();
        Theme.AddRecentProject(_editorFolder, editorMode: true);
        _start.Reload();
        if (_startPage != null) { _editorTabs.Remove(_startPage); _startPage = null; }
        WatchProject(_editorFolder);
        _terminals.ProjectChanged();
        _project.SetRoot(_editorFolder);
        Text = $"asmdbg — {_editorFolder} (Modo Editor)";
        Log($"[editor] {_editorFolder}");
        SetState("pronto");
        _statusView.Set(right: "Modo Editor · " + ProjectTree.NameOf(_editorFolder));
        UpdateCodeHeader();
        UpdateButtons();
        _project.Focus();
    }

    /// <summary>Barra, paineis e abas do modo atual (projeto ou Modo Editor).</summary>
    private void ApplyMode()
    {
        foreach (var b in _projectButtons) b.Visible = !EditorMode;
        _btnBrowser.Visible = EditorMode;
        _top.EditorMode = _statusView.EditorMode = _shell.EditorMode = EditorMode;
        _leftTabs.Show(EditorMode ? [_tabProject] : _leftItems);
        _bottomTabs.Show(EditorMode ? [_tabFindings, _tabOutput, _tabTerminal, _tabSearch] : _bottomItems);
        _findingsList.SetColumn(1, "ID", EditorMode ? 210 : 82); // as regras dos servers tem nomes, nao codigos curtos
        _findingsList.SetColumn(3, EditorMode ? "Origem" : "Função", EditorMode ? 110 : 140);
        _statusView.Set(loc: "", rsp: "", rspBad: false);
    }

    /// <summary>Barra de status do Modo Editor: posicao do cursor, linguagem, codificacao e quebra de linha.</summary>
    private void UpdateEditorStatus()
    {
        if (!EditorMode) return;
        var view = CurrentView;
        _btnBrowserPage.Enabled = WebBrowserLauncher.IsPage(view?.FilePath);
        UpdateServerStatus();
        _statusView.Set(loc: view == null ? "" : $"linha {view.CaretLine}, coluna {view.CaretColumn + 1}",
            rsp: view == null ? "" : $"{view.Language.Name} · {TextFile.NameOf(view.FileEncoding)} · {(view.UsesCrlf ? "CRLF" : "LF")}");
    }

    // ───────────────────────── ler e gravar (os dois modos) ─────────────────────────
    /// <summary>Texto do disco na codificacao dele; num projeto, o servidor diz quais linhas tem codigo.</summary>
    private async Task<(string Text, Encoding Encoding, int[] CodeLines)?> ReadSource(string path)
    {
        int[] codeLines = [];
        if (!EditorMode)
        {
            if (_backend == null || await _backend.Call("source", new { path }) is not { } res) return null;
            codeLines = res["code_lines"]!.AsArray().Select(n => n!.GetValue<int>()).ToArray();
        }
        var (text, encoding) = TextFile.Read(path);
        return (text, encoding, codeLines);
    }

    private void SaveEditor(string path, (TabItem Page, CodeView View) ed)
    {
        var view = ed.View;
        var used = TextFile.Write(path, view.SourceText, view.FileEncoding);
        if (used != view.FileEncoding)
        {
            Log($"[editor] {path}: salvo em {TextFile.NameOf(used)}, porque o texto tem caracteres que não existem em {TextFile.NameOf(view.FileEncoding)}");
            _toast.Show($"SALVO EM {TextFile.NameOf(used)} (ERA {TextFile.NameOf(view.FileEncoding)})", 3600);
            view.FileEncoding = used;
        }
        RememberFileState(path);
        view.MarkSaved();
        _servers?.Saved(view);
        ForgetBuildDiagnostics(path);
        ed.Page.Text = Path.GetFileName(path);
        _editorTabs.Refresh(ed.Page);
    }

    /// <summary>Pergunta uma vez pelas alteracoes nao salvas (salvar / descartar); falso = cancelado, nada muda.</summary>
    private bool ConfirmUnsaved(IReadOnlyList<KeyValuePair<string, (TabItem Page, CodeView View)>> editors, string title)
    {
        var dirty = editors.Where(kv => kv.Value.View.IsDirty).ToList();
        if (dirty.Count == 0) return true;
        string names = string.Join(Environment.NewLine, dirty.Select(kv => "  " + Path.GetFileName(kv.Key)));
        string msg = dirty.Count == 1
            ? $"Salvar as alterações em {Path.GetFileName(dirty[0].Key)} antes de fechar?"
            : $"{dirty.Count} arquivos têm alterações não salvas:{Environment.NewLine}{names}{Environment.NewLine}{Environment.NewLine}Salvar antes de fechar?";
        var answer = AskUnsaved(msg, title);
        if (answer == DialogResult.Yes) foreach (var (path, ed) in dirty) SaveEditor(path, ed);
        return answer != DialogResult.Cancel;
    }

    /// <summary>Pergunta das alteracoes nao salvas (os testes trocam para nao abrir janela).</summary>
    internal Func<string, string, DialogResult> AskUnsaved;

    /// <summary>Fecha todos os arquivos sem perguntar (ver ConfirmUnsaved).</summary>
    private void ClearEditors()
    {
        foreach (var (page, view) in _editors.Values) { _editorTabs.Remove(page); view.Dispose(); }
        _editors.Clear();
        _fileStates.Clear();
        _bpIds.Clear();
    }
}
