using System.ComponentModel;
using System.Drawing.Drawing2D;

namespace AsmdbgUI;

/// <summary>Arvore de todo o projeto (pastas e arquivos do disco), lida sob demanda: uma pasta so e
/// listada quando aberta. Nome novo/renomear sao editados na propria linha (Enter confirma, Esc cancela);
/// as operacoes no disco ficam com quem usa (eventos e callbacks).</summary>
public sealed class ProjectTree : NeonControl
{
    public sealed record Node(string Path, bool IsDir, int Depth, bool IsNew = false);

    /// <summary>Nomes que nunca aparecem (o resto, inclusive arquivos ocultos, aparece).</summary>
    public static readonly HashSet<string> HiddenNames = new(StringComparer.OrdinalIgnoreCase) { ".git" };

    private static readonly HashSet<string> CodeExt = new(StringComparer.OrdinalIgnoreCase)
        { ".asm", ".nasm", ".inc", ".s", ".c", ".h", ".txt", ".toml", ".md", ".cmake", ".json" };

    private string? _root;
    private readonly HashSet<string> _expanded = new(StringComparer.OrdinalIgnoreCase);
    private List<Node> _rows = [];
    private int _hover = -1, _sel = -1;
    private string? _active;
    private readonly NeonScrollBar _v = new(true) { Dock = DockStyle.Right, Visible = false };

    // edicao na linha
    private TextBox? _edit;
    private Func<string, string?>? _commit;
    private Node? _editNode;
    private bool _ending;

    public ProjectTree()
    {
        SetStyle(ControlStyles.Selectable, true);
        Controls.Add(_v);
        _v.Scroll += (_, _) => { CancelEdit(); Invalidate(); };
        Font = Theme.Tree;
    }

    /// <summary>Clique (ou Enter) num arquivo.</summary>
    public event Action<string>? FileActivated;
    /// <summary>Clique direito: caminho da linha (null = area vazia) e ponto do clique.</summary>
    public event Action<string?, Point>? ContextRequested;
    public event Action<string>? RenameRequested;
    public event Action<string>? DeleteRequested;

    /// <summary>Como mostrar erro de nome (os testes trocam para nao abrir janela).</summary>
    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public Action<string> ShowError { get; set; } = msg => MessageBox.Show(msg, "asmdbg", MessageBoxButtons.OK, MessageBoxIcon.Warning);

    public string? Root => _root;
    public IReadOnlyList<Node> Rows => _rows;
    public TextBox? EditBox => _edit;
    public string? SelectedPath => _sel >= 0 && _sel < _rows.Count && !_rows[_sel].IsNew ? _rows[_sel].Path : null;
    private static int RowH => Theme.S(22);

    [Browsable(false), DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public string? ActivePath { get => _active; set { if (!string.Equals(_active, value, StringComparison.OrdinalIgnoreCase)) { _active = value; Invalidate(); } } }

    public void SetRoot(string? root)
    {
        CancelEdit();
        _root = root == null ? null : Normal(root);
        _expanded.Clear();
        if (_root != null) _expanded.Add(_root);
        _sel = -1;
        _v.Value = 0;
        Reload();
    }

    /// <summary>Reload que nao atrapalha um nome sendo digitado (a janela pode ganhar o foco no meio).</summary>
    public void RefreshFromDisk() { if (_edit == null) Reload(); }

    /// <summary>Le de novo as pastas abertas (o disco pode ter mudado); mantem abertas e selecao.</summary>
    public void Reload()
    {
        string? keep = SelectedPath;
        _expanded.RemoveWhere(d => !Directory.Exists(d));
        _rows = [];
        if (_root != null && Directory.Exists(_root))
        {
            _rows.Add(new Node(_root, true, 0));
            if (_expanded.Contains(_root)) AddChildren(_root, 1);
        }
        _sel = keep == null ? -1 : _rows.FindIndex(r => SamePath(r.Path, keep));
        _hover = -1;
        UpdateScroll();
        Invalidate();
    }

    private void AddChildren(string dir, int depth)
    {
        foreach (var (path, isDir) in List(dir))
        {
            _rows.Add(new Node(path, isDir, depth));
            if (isDir && _expanded.Contains(path)) AddChildren(path, depth + 1);
        }
    }

    /// <summary>Conteudo de uma pasta: pastas primeiro, depois arquivos, por nome.</summary>
    public static List<(string Path, bool IsDir)> List(string dir)
    {
        var dirs = new List<string>();
        var files = new List<string>();
        try
        {
            foreach (var e in new DirectoryInfo(dir).EnumerateFileSystemInfos())
            {
                if (HiddenNames.Contains(e.Name)) continue;
                if ((e.Attributes & FileAttributes.Directory) != 0) dirs.Add(e.FullName);
                else files.Add(e.FullName);
            }
        }
        catch (UnauthorizedAccessException) { }
        catch (IOException) { }
        var cmp = StringComparer.OrdinalIgnoreCase;
        dirs.Sort((a, b) => cmp.Compare(System.IO.Path.GetFileName(a), System.IO.Path.GetFileName(b)));
        files.Sort((a, b) => cmp.Compare(System.IO.Path.GetFileName(a), System.IO.Path.GetFileName(b)));
        return [.. dirs.Select(d => (d, true)), .. files.Select(f => (f, false))];
    }

    public static bool SamePath(string a, string b) =>
        string.Equals(Normal(a), Normal(b), StringComparison.OrdinalIgnoreCase);

    /// <summary>Caminho completo sem a barra do fim, menos na raiz de um disco ("D:" seria a pasta atual do D).</summary>
    private static string Normal(string path) => System.IO.Path.TrimEndingDirectorySeparator(System.IO.Path.GetFullPath(path));

    /// <summary>Nome da pasta ou do arquivo; a raiz de um disco nao tem nome, entao vale o caminho.</summary>
    public static string NameOf(string path) => System.IO.Path.GetFileName(path) is { Length: > 0 } name ? name : path;

    public bool IsExpanded(string dir) => _expanded.Contains(Normal(dir));

    public void Toggle(string dir)
    {
        dir = Normal(dir);
        if (!_expanded.Remove(dir)) _expanded.Add(dir);
        Reload();
    }

    /// <summary>Abre as pastas ate o caminho e seleciona a linha.</summary>
    public void Reveal(string path)
    {
        if (_root == null) return;
        path = System.IO.Path.GetFullPath(path);
        for (var d = System.IO.Path.GetDirectoryName(path); d != null && d.StartsWith(_root, StringComparison.OrdinalIgnoreCase); d = System.IO.Path.GetDirectoryName(d))
            _expanded.Add(Normal(d));
        Reload();
        Select(_rows.FindIndex(r => SamePath(r.Path, path)));
    }

    private void Select(int i)
    {
        _sel = i;
        EnsureVisible(i);
        Invalidate();
    }

    /// <summary>Nome invalido para arquivo/pasta no Windows: mensagem; valido: null.</summary>
    public static string? ValidateName(string name)
    {
        if (string.IsNullOrWhiteSpace(name)) return "Digite um nome.";
        if (name != name.Trim()) return "O nome não pode começar nem terminar com espaço.";
        if (name is "." or "..") return "Nome inválido.";
        if (name.EndsWith('.')) return "O nome não pode terminar com ponto.";
        char bad = name.FirstOrDefault(c => System.IO.Path.GetInvalidFileNameChars().Contains(c));
        if (bad != default) return $"O nome não pode ter o caractere '{bad}'.";
        string stem = System.IO.Path.GetFileNameWithoutExtension(name).ToUpperInvariant();
        if (stem is "CON" or "PRN" or "AUX" or "NUL" || System.Text.RegularExpressions.Regex.IsMatch(stem, "^(COM|LPT)[1-9]$"))
            return $"\"{name}\" é um nome reservado do Windows.";
        return null;
    }

    // ───────────── edicao na linha ─────────────
    /// <summary>Linha de nome novo dentro de 'dir'; commit devolve null (ok) ou a mensagem de erro.</summary>
    public void BeginCreate(string dir, bool isDir, Func<string, string?> commit, string initial = "")
    {
        dir = Normal(dir);
        CancelEdit();
        _expanded.Add(dir);
        Reload();
        int at = _rows.FindIndex(r => SamePath(r.Path, dir));
        int depth = at < 0 ? 1 : _rows[at].Depth + 1;
        var node = new Node(System.IO.Path.Combine(dir, "?novo"), isDir, depth, IsNew: true);
        int pos = at + 1;
        // pasta nova entra antes das pastas filhas; arquivo novo depois delas (com o que tiverem aberto)
        if (!isDir) while (pos < _rows.Count && _rows[pos].Depth >= depth && (_rows[pos].Depth > depth || _rows[pos].IsDir)) pos++;
        _rows.Insert(pos, node);
        UpdateScroll();
        StartEdit(pos, node, initial, commit, selectStem: false);
    }

    public void BeginRename(string path, Func<string, string?> commit)
    {
        int i = _rows.FindIndex(r => SamePath(r.Path, path));
        if (i < 0) { Reveal(path); i = _rows.FindIndex(r => SamePath(r.Path, path)); }
        if (i < 0) return;
        StartEdit(i, _rows[i], System.IO.Path.GetFileName(path), commit, selectStem: !_rows[i].IsDir);
    }

    private void StartEdit(int row, Node node, string text, Func<string, string?> commit, bool selectStem)
    {
        if (_edit != null) EndEdit();
        Select(row);
        _editNode = node;
        _commit = commit;
        _edit = new TextBox { BorderStyle = BorderStyle.FixedSingle, BackColor = Theme.Panel2, ForeColor = Theme.Ink, Font = Font, Text = text };
        _edit.Bounds = EditBounds(row);
        _edit.KeyDown += (_, e) =>
        {
            if (e.KeyCode == Keys.Enter) { e.SuppressKeyPress = true; CommitEdit(); }
            else if (e.KeyCode == Keys.Escape) { e.SuppressKeyPress = true; CancelEdit(); }
        };
        _edit.LostFocus += (_, _) => { if (!_ending) CommitEdit(); };
        Controls.Add(_edit);
        int stem = selectStem ? System.IO.Path.GetFileNameWithoutExtension(text).Length : text.Length;
        _edit.Select(0, stem > 0 ? stem : text.Length);
        _edit.Focus();
    }

    private Rectangle EditBounds(int row)
    {
        var r = RowRect(row);
        int x = TextX(_rows[row]);
        return new Rectangle(x - Theme.S(3), r.Y + Theme.S(1), Math.Max(Theme.S(60), r.Right - x - Theme.S(6)), r.Height - Theme.S(2));
    }

    /// <summary>Confirma o nome digitado (Enter ou perder o foco). Nome vazio numa linha nova so cancela.</summary>
    public void CommitEdit()
    {
        if (_edit == null || _commit == null || _editNode == null) return;
        string text = _edit.Text;
        var node = _editNode;
        var commit = _commit;
        bool isNew = node.IsNew;
        string original = isNew ? "" : System.IO.Path.GetFileName(node.Path);
        EndEdit();
        if (isNew && text.Trim().Length == 0) { Reload(); return; }
        if (!isNew && text == original) return;
        string? err = ValidateName(text) ?? commit(text);
        if (err == null) { if (isNew) Reload(); return; }
        ShowError(err);
        if (isNew) BeginCreate(System.IO.Path.GetDirectoryName(node.Path)!, node.IsDir, commit, text);
        else
        {
            int i = _rows.FindIndex(r => SamePath(r.Path, node.Path));
            if (i >= 0) StartEdit(i, _rows[i], text, commit, selectStem: false);
        }
    }

    public void CancelEdit()
    {
        if (_edit == null) return;
        bool wasNew = _editNode?.IsNew == true;
        EndEdit();
        if (wasNew) Reload();
    }

    private void EndEdit()
    {
        if (_edit == null) return;
        _ending = true;
        var box = _edit;
        _edit = null;
        _commit = null;
        _editNode = null;
        Controls.Remove(box);
        box.Dispose();
        _ending = false;
        if (!IsDisposed && CanFocus) Focus();
    }

    // ───────────── layout e pintura ─────────────
    private int ContentHeight => _rows.Count * RowH + Theme.S(12);

    private void UpdateScroll()
    {
        _v.Minimum = 0;
        _v.LargeChange = Math.Max(1, Height);
        _v.Maximum = Math.Max(0, ContentHeight);
        _v.Visible = ContentHeight > Height;
    }

    protected override void OnResize(EventArgs e) { base.OnResize(e); UpdateScroll(); }

    private Rectangle RowRect(int i) =>
        new(0, Theme.S(6) - _v.Value + i * RowH, Width - (_v.Visible ? _v.Width : 0), RowH);

    /// <summary>Area da linha do caminho (vazia se nao estiver visivel na arvore).</summary>
    public Rectangle RowBounds(string path)
    {
        int i = _rows.FindIndex(r => SamePath(r.Path, path));
        return i < 0 ? Rectangle.Empty : RowRect(i);
    }

    private static int Indent(Node n) => Theme.S(8) + n.Depth * Theme.S(14);
    private static int TextX(Node n) => Indent(n) + Theme.S(34);

    private void EnsureVisible(int i)
    {
        if (i < 0) return;
        var r = RowRect(i);
        if (r.Y < 0) _v.Value = Math.Max(0, _v.Value + r.Y - Theme.S(6));
        else if (r.Bottom > Height) _v.Value = _v.Value + r.Bottom - Height + Theme.S(6);
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        var g = e.Graphics;
        g.Clear(Theme.Panel);
        g.SmoothingMode = SmoothingMode.AntiAlias;
        if (_root == null)
        {
            Theme.Text(g, "Abra um projeto (botão Projeto).", Theme.UiSmall, Theme.Mut, new Rectangle(Theme.S(12), Theme.S(8), Width - Theme.S(20), Theme.S(22)));
            return;
        }
        for (int i = 0; i < _rows.Count; i++)
        {
            var r = RowRect(i);
            if (r.Bottom < 0) continue;
            if (r.Y > Height) break;
            if (!r.IntersectsWith(e.ClipRectangle)) continue;
            var n = _rows[i];
            bool active = !n.IsDir && _active != null && SamePath(n.Path, _active);
            if (i == _sel) { using var b = new SolidBrush(Theme.Cur); g.FillRectangle(b, r); }
            else if (active || i == _hover) { using var b = new SolidBrush(Theme.Sel); g.FillRectangle(b, r); }
            int x = Indent(n);
            if (n.IsDir && !n.IsNew)
                Theme.Text(g, _expanded.Contains(n.Path) ? "▾" : "▸", Theme.Icon, Theme.Mut, new Rectangle(x, r.Y, Theme.S(14), r.Height));
            Theme.Text(g, n.IsDir ? "🗀" : "🗋", Theme.Icon, n.IsDir ? Theme.Acc2 : Theme.Dim, new Rectangle(x + Theme.S(14), r.Y, Theme.S(20), r.Height));
            if (n.IsNew) continue; // a caixa de texto cobre o nome
            string name = NameOf(n.Path);
            bool code = n.IsDir || CodeExt.Contains(System.IO.Path.GetExtension(n.Path)) || name.Equals("CMakeLists.txt", StringComparison.OrdinalIgnoreCase);
            var tr = new Rectangle(TextX(n), r.Y, r.Right - TextX(n) - Theme.S(6), r.Height);
            Theme.Text(g, n.Depth == 0 ? name.ToUpperInvariant() : name, n.Depth == 0 ? Theme.UiBold : Font, code ? Theme.Ink : Theme.Mut, tr);
        }
    }

    private int HitRow(Point p)
    {
        for (int i = 0; i < _rows.Count; i++) if (RowRect(i).Contains(p)) return i;
        return -1;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        int h = HitRow(e.Location);
        if (h != _hover) { _hover = h; Invalidate(); }
    }

    protected override void OnMouseLeave(EventArgs e) { _hover = -1; Invalidate(); base.OnMouseLeave(e); }

    protected override void OnMouseDown(MouseEventArgs e)
    {
        Focus();
        int h = HitRow(e.Location);
        if (h >= 0 && _rows[h].IsNew) return;
        if (e.Button == MouseButtons.Right)
        {
            if (h >= 0) Select(h);
            ContextRequested?.Invoke(h >= 0 ? _rows[h].Path : null, e.Location);
            return;
        }
        if (e.Button != MouseButtons.Left || h < 0) return;
        Select(h);
        Activate(h);
    }

    private void Activate(int i)
    {
        var n = _rows[i];
        if (n.IsDir) Toggle(n.Path);
        else FileActivated?.Invoke(n.Path);
    }

    protected override void OnMouseWheel(MouseEventArgs e)
    {
        CancelEdit();
        _v.Value -= Math.Sign(e.Delta) * RowH * 3;
        Invalidate();
    }

    protected override bool IsInputKey(Keys keyData) =>
        (keyData & Keys.KeyCode) is Keys.Up or Keys.Down or Keys.Left or Keys.Right or Keys.Home or Keys.End || base.IsInputKey(keyData);

    protected override void OnKeyDown(KeyEventArgs e)
    {
        if (_edit != null) return;
        string? path = SelectedPath;
        bool isDir = path != null && _rows[_sel].IsDir;
        switch (e.KeyCode)
        {
            case Keys.Up: Select(Math.Max(0, _sel - 1)); break;
            case Keys.Down: Select(Math.Min(_rows.Count - 1, _sel + 1)); break;
            case Keys.Home: Select(_rows.Count > 0 ? 0 : -1); break;
            case Keys.End: Select(_rows.Count - 1); break;
            case Keys.Right when isDir && !IsExpanded(path!): Toggle(path!); break;
            case Keys.Left when isDir && IsExpanded(path!): Toggle(path!); break;
            case Keys.Left when path != null && _sel > 0:
                int parent = _rows.FindLastIndex(_sel - 1, r => r.Depth < _rows[_sel].Depth);
                if (parent >= 0) Select(parent);
                break;
            case Keys.Enter when _sel >= 0: Activate(_sel); break;
            case Keys.F2 when path != null && _rows[_sel].Depth > 0: RenameRequested?.Invoke(path); break;
            case Keys.Delete when path != null && _rows[_sel].Depth > 0: DeleteRequested?.Invoke(path); break;
            default: base.OnKeyDown(e); return;
        }
        e.Handled = true;
    }
}

/// <summary>Operacoes de caminho usadas ao renomear/apagar (testaveis sem disco).</summary>
public static class PathOps
{
    /// <summary>Caminho 'path' depois de 'from' virar 'to' (arquivo ou pasta); null se nao e afetado.</summary>
    public static string? Remap(string path, string from, string to)
    {
        path = Path.GetFullPath(path);
        from = Path.GetFullPath(from).TrimEnd('\\', '/');
        to = Path.GetFullPath(to).TrimEnd('\\', '/');
        if (string.Equals(path, from, StringComparison.OrdinalIgnoreCase)) return to;
        string prefix = from + Path.DirectorySeparatorChar;
        return path.StartsWith(prefix, StringComparison.OrdinalIgnoreCase) ? to + path[from.Length..] : null;
    }

    /// <summary>'path' e 'target' ou fica dentro da pasta 'target'.</summary>
    public static bool IsUnder(string path, string target) => Remap(path, target, target) != null;

    /// <summary>Escapa os curingas do fnmatch ([, *, ?) num caminho usado em chave de [suppress].</summary>
    public static string FnEscape(string s) =>
        string.Concat(s.Select(c => c switch { '[' => "[[]", '*' => "[*]", '?' => "[?]", _ => c.ToString() }));

    /// <summary>Parece texto (abre no editor): ate 8 MB e sem byte zero no comeco.</summary>
    public static bool LooksLikeText(string path)
    {
        try
        {
            var info = new FileInfo(path);
            if (!info.Exists) return false;
            if (info.Length > 8 * 1024 * 1024) return false;
            using var fs = info.OpenRead();
            var buf = new byte[8000];
            int n = fs.Read(buf, 0, buf.Length);
            if (TextFile.BomOf(buf.AsSpan(0, n)) != null) return true; // UTF-16 tem bytes zero
            return Array.IndexOf(buf, (byte)0, 0, n) < 0;
        }
        catch (IOException) { return false; }
        catch (UnauthorizedAccessException) { return false; }
    }
}
