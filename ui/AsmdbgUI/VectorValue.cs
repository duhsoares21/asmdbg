using System.Buffers.Binary;
using System.Globalization;
using System.Text.Json.Nodes;

namespace AsmdbgUI;

/// <summary>O valor de um XMM, YMM ou ZMM (128, 256 ou 512 bits) e as leituras dele. O elemento 0 de cada
/// leitura e o dos bits baixos.</summary>
public sealed class VectorValue
{
    private readonly byte[] _bytes;   // byte 0 = bits 7-0

    private VectorValue(byte[] bytes) => _bytes = bytes;

    /// <summary>"f00f…01": 32, 64 ou 128 algarismos hex, bit mais alto primeiro; null se nao for isso.</summary>
    public static VectorValue? Parse(string? hex)
    {
        if (hex is not { Length: 32 or 64 or 128 } || !hex.All(char.IsAsciiHexDigit)) return null;
        var bytes = Convert.FromHexString(hex);
        Array.Reverse(bytes);
        return new VectorValue(bytes);
    }

    public int Bits => _bytes.Length * 8;

    /// <summary>Os bits baixos: o XMM dentro do YMM, o YMM dentro do ZMM.</summary>
    public VectorValue Low(int bits) => bits >= Bits ? this : new VectorValue(_bytes[..(bits / 8)]);

    public string Hex => "0x" + Convert.ToHexString(_bytes.Reverse().ToArray());
    public float[] Floats => Read(4, s => BinaryPrimitives.ReadSingleLittleEndian(s));
    public double[] Doubles => Read(8, s => BinaryPrimitives.ReadDoubleLittleEndian(s));
    public int[] Int32s => Read(4, s => BinaryPrimitives.ReadInt32LittleEndian(s));
    public sbyte[] Int8s => Read(1, s => (sbyte)s[0]);

    private delegate T Reader<T>(ReadOnlySpan<byte> element);

    private T[] Read<T>(int size, Reader<T> read)
    {
        var values = new T[_bytes.Length / size];
        for (int i = 0; i < values.Length; i++) values[i] = read(_bytes.AsSpan(i * size, size));
        return values;
    }

    /// <summary>As leituras como texto, elemento 0 primeiro. digits = 0: todos os algarismos necessarios.</summary>
    public (string Type, string[] Elements)[] Readings(int digits = 0)
    {
        string format = digits > 0 ? "G" + digits.ToString(CultureInfo.InvariantCulture) : "R";
        var inv = CultureInfo.InvariantCulture;
        return
        [
            ("float", [.. Floats.Select(v => v.ToString(format, inv))]),
            ("double", [.. Doubles.Select(v => v.ToString(format, inv))]),
            ("int32", [.. Int32s.Select(v => v.ToString(inv))]),
            ("int8", [.. Int8s.Select(v => v.ToString(inv))]),
        ];
    }
}

/// <summary>Os registradores vetoriais de uma parada: o que a CPU tem e o valor mais largo conhecido de cada um.</summary>
public sealed class VectorRegisters
{
    private readonly Dictionary<int, VectorValue> _values = [];
    private readonly Dictionary<string, ulong> _masks = new(StringComparer.OrdinalIgnoreCase);

    public bool HasAvx { get; private init; }
    public bool HasAvx512 { get; private init; }

    /// <summary>Campos vectors, avx, avx512, wide_vectors e masks do estado do servidor.</summary>
    public static VectorRegisters FromState(JsonObject state)
    {
        var result = new VectorRegisters
        {
            HasAvx = state["avx"]?.GetValue<bool>() == true,
            HasAvx512 = state["avx512"]?.GetValue<bool>() == true,
        };
        // os largos por ultimo: contem os XMM
        foreach (var v in (state["vectors"]?.AsArray() ?? []).Concat(state["wide_vectors"]?.AsArray() ?? []))
            if (VectorValue.Parse(v?["hex"]?.GetValue<string>()) is { } value)
                result._values[int.Parse(v!["name"]!.GetValue<string>()[3..], CultureInfo.InvariantCulture)] = value;
        foreach (var k in state["masks"]?.AsArray() ?? [])
            result._masks[k!["name"]!.GetValue<string>()] = ulong.Parse(k["hex"]!.GetValue<string>(), NumberStyles.HexNumber, CultureInfo.InvariantCulture);
        return result;
    }

    /// <summary>O registrador n com essa largura; null se ela nao e conhecida.</summary>
    public VectorValue? Value(int n, int bits) => _values.TryGetValue(n, out var v) && v.Bits >= bits ? v.Low(bits) : null;

    /// <summary>A maior largura conhecida que cabe em bits (o YMM para quem pediu um ZMM que a CPU nao tem).</summary>
    public VectorValue? Widest(int n, int bits) => _values.TryGetValue(n, out var v) ? v.Low(bits) : null;

    public ulong? Mask(string name) => _masks.TryGetValue(name, out ulong v) ? v : null;

    /// <summary>Se a CPU (e o Windows) tem o registrador n com essa largura.</summary>
    public bool IsAvailable(int n, int bits) => n >= 16 || bits > 256 ? HasAvx512 : bits <= 128 || HasAvx;

    /// <summary>Por que nao ha valor para esse registrador; registers null = sem processo parado.</summary>
    public static string Missing(VectorRegisters? registers, string name, int n, int bits) =>
        registers == null ? "Valor: aparece aqui quando o programa estiver parado no depurador."
        : !registers.IsAvailable(n, bits) ? $"{name}: não disponível nesta CPU (precisa de {(n >= 16 || bits > 256 ? "AVX-512" : "AVX")})."
        : $"Valor: o depurador não informou o {name} nesta parada.";
}
