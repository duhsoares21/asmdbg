namespace AsmdbgUI;

/// <summary>Historico de navegacao (E4): cada F12 grava a origem e o destino; Alt+Esquerda volta,
/// Alt+Direita avanca; um pulo novo descarta o que estava a frente.</summary>
public sealed class NavHistory
{
    private readonly List<(string Path, int Line, int Col)> _items = [];
    private int _pos = -1;
    public const int Limit = 100;

    public int Count => _items.Count;
    public int Position => _pos;

    public void Jump((string Path, int Line, int Col) from, (string Path, int Line, int Col) to)
    {
        if (_pos < _items.Count - 1) _items.RemoveRange(_pos + 1, _items.Count - _pos - 1);
        if (_items.Count == 0 || !Same(_items[^1], from)) _items.Add(from);
        if (!Same(_items[^1], to)) _items.Add(to);
        while (_items.Count > Limit) _items.RemoveAt(0);
        _pos = _items.Count - 1;
    }

    public (string Path, int Line, int Col)? Back() => _pos > 0 ? _items[--_pos] : null;

    public (string Path, int Line, int Col)? Forward() => _pos < _items.Count - 1 ? _items[++_pos] : null;

    private static bool Same((string Path, int Line, int Col) a, (string Path, int Line, int Col) b) =>
        string.Equals(a.Path, b.Path, StringComparison.OrdinalIgnoreCase) && a.Line == b.Line;
}
