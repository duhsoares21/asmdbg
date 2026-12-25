namespace AsmdbgUI;

/// <summary>Aba Terminal: ir e voltar entre o codigo e os terminais.</summary>
public sealed partial class MainForm
{
    private readonly TerminalPanel _terminals;
    private readonly TabItem _tabTerminal;

    /// <summary>Pasta em que os terminais abrem: a aberta (projeto ou Modo Editor) ou, sem ela, a do executavel.</summary>
    private string? TerminalFolder => OpenFolder != null ? Path.GetFullPath(OpenFolder) : _program != null ? Path.GetDirectoryName(Path.GetFullPath(_program)) : null;

    private TerminalPanel BuildTerminals()
    {
        var panel = new TerminalPanel(() => TerminalFolder);
        panel.Status += Announce;
        panel.LeaveRequested += FocusEditor;
        return panel;
    }

    private void FocusEditor() => _editorTabs.Selected?.Content.Focus();

    /// <summary>Ctrl+': do codigo para o terminal e de volta.</summary>
    private void ToggleTerminal()
    {
        if (_terminals.ContainsFocus) { FocusEditor(); return; }
        ShowTerminals();
        _terminals.Activate();
    }

    private void OpenNewTerminal()
    {
        // mostrar o painel vazio ja abre o primeiro
        bool first = _terminals.Current == null && _bottomTabs.Selected != _tabTerminal;
        ShowTerminals();
        if (!first) _terminals.OpenNew();
    }

    private void ShowTerminals()
    {
        SetFocusMode(false);
        _bottomTabs.Select(_tabTerminal);
    }
}
