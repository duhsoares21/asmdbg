namespace AsmdbgUI;

public enum RegKind { Gpr, Vector, Mask, Mxcsr, Ip, Flags, Segment, Control, Debug, X87 }

/// <summary>Um nome de registrador: largura, bits que ocupa dentro do registrador "pai" (o maior da
/// familia) e o texto explicativo mostrado no mapa.</summary>
public sealed record RegInfo(string Name, int Bits, int Lo, string Parent, RegKind Kind, string Title, IReadOnlyList<string> Notes)
{
    public int Hi => Lo + Bits - 1;
    public bool IsParent => Name == Parent;
}

/// <summary>Catalogo dos registradores do mapa (docs/register-map.jpeg) com o que o asmdbg sabe deles.</summary>
public static class RegisterCatalog
{
    private static readonly Dictionary<string, RegInfo> _all = new(StringComparer.OrdinalIgnoreCase);
    private static readonly Dictionary<string, (string Win64, string SysV)> _abi = new(StringComparer.OrdinalIgnoreCase);

    public static IReadOnlyDictionary<string, RegInfo> All => _all;

    /// <summary>Os 16 GPR: (64, 32, 16, 8 baixo, 8 alto ou null).</summary>
    public static readonly (string Q, string D, string W, string B, string? H)[] Gprs =
    [
        ("RAX", "EAX", "AX", "AL", "AH"), ("RBX", "EBX", "BX", "BL", "BH"), ("RCX", "ECX", "CX", "CL", "CH"), ("RDX", "EDX", "DX", "DL", "DH"),
        ("RSI", "ESI", "SI", "SIL", null), ("RDI", "EDI", "DI", "DIL", null), ("RBP", "EBP", "BP", "BPL", null), ("RSP", "ESP", "SP", "SPL", null),
        ("R8", "R8D", "R8W", "R8B", null), ("R9", "R9D", "R9W", "R9B", null), ("R10", "R10D", "R10W", "R10B", null), ("R11", "R11D", "R11W", "R11B", null),
        ("R12", "R12D", "R12W", "R12B", null), ("R13", "R13D", "R13W", "R13B", null), ("R14", "R14D", "R14W", "R14B", null), ("R15", "R15D", "R15W", "R15B", null),
    ];

    public static readonly string[] Segments = ["CS", "DS", "ES", "FS", "GS", "SS"];
    public static readonly string[] Controls = ["CR0", "CR2", "CR3", "CR4", "CR8"];
    public static readonly string[] Debugs = ["DR0", "DR1", "DR2", "DR3", "DR6", "DR7"];

    static RegisterCatalog()
    {
        Abi("RAX", "volátil; valor de retorno inteiro/ponteiro", "volátil; valor de retorno; em call variádica AL = nº de registradores vetoriais usados");
        Abi("RBX", "preservado pela função chamada (salve antes de usar)", "preservado pela função chamada");
        Abi("RCX", "1º argumento inteiro; volátil", "4º argumento inteiro; volátil (syscall destrói RCX)");
        Abi("RDX", "2º argumento inteiro; volátil", "3º argumento inteiro; 2º valor de retorno; volátil");
        Abi("RSI", "preservado pela função chamada", "2º argumento inteiro; volátil");
        Abi("RDI", "preservado pela função chamada", "1º argumento inteiro; volátil");
        Abi("RBP", "preservado pela função chamada; ponteiro de frame opcional", "preservado pela função chamada; ponteiro de frame opcional");
        Abi("RSP", "ponteiro da pilha; RSP ≡ 0 (mod 16) antes do call, com 32 bytes de shadow space reservados",
            "ponteiro da pilha; RSP ≡ 0 (mod 16) antes do call; 128 bytes de red zone abaixo de RSP");
        Abi("R8", "3º argumento inteiro; volátil", "5º argumento inteiro; volátil");
        Abi("R9", "4º argumento inteiro; volátil", "6º argumento inteiro; volátil");
        Abi("R10", "volátil", "volátil (cadeia estática; 4º argumento de syscall)");
        Abi("R11", "volátil", "volátil (syscall guarda RFLAGS em R11)");
        foreach (var r in new[] { "R12", "R13", "R14", "R15" }) Abi(r, "preservado pela função chamada", "preservado pela função chamada");

        var implicitUse = new Dictionary<string, string>
        {
            ["RAX"] = "Uso implícito: mul/div (RDX:RAX), cpuid, cmpxchg, stos/lods/scas (AL/AX/EAX/RAX).",
            ["RCX"] = "Uso implícito: contador de rep e loop; CL é a contagem de shl/shr/sar/rol/ror com contagem variável.",
            ["RDX"] = "Uso implícito: metade alta de mul/div (RDX:RAX), cqo/cdq, porta em in/out.",
            ["RSI"] = "Uso implícito: origem de movs/lods/cmps.",
            ["RDI"] = "Uso implícito: destino de movs/stos/scas/cmps.",
            ["RSP"] = "Uso implícito: push/pop/call/ret.",
            ["RBP"] = "leave = mov rsp, rbp + pop rbp.",
        };
        foreach (var (q, d, w, b, h) in Gprs)
        {
            bool legacy = h != null, ext = q.StartsWith("R", StringComparison.Ordinal) && char.IsDigit(q[1]);
            var parentNotes = new List<string> { "Registrador inteiro de 64 bits (QWORD)." };
            if (ext) parentNotes.Add("R8–R15 só existem em modo 64 bits; a instrução que os usa leva prefixo REX (ou VEX/EVEX).");
            if (implicitUse.TryGetValue(q, out var use)) parentNotes.Add(use);
            Add(new RegInfo(q, 64, 0, q, RegKind.Gpr, "registrador de uso geral, 64 bits", parentNotes));
            Add(new RegInfo(d, 32, 0, q, RegKind.Gpr, $"bits 31–0 de {q} (DWORD)",
                [$"Escrever em {d} ZERA os bits 63–32 de {q}: mov {d.ToLowerInvariant()}, 1 deixa {q} = 1.",
                 "É o jeito mais curto de zerar um registrador inteiro: xor " + d.ToLowerInvariant() + ", " + d.ToLowerInvariant() + "."]));
            Add(new RegInfo(w, 16, 0, q, RegKind.Gpr, $"bits 15–0 de {q} (WORD)",
                [$"Escrever em {w} preserva os bits 63–16 de {q}.", "Instruções de 16 bits levam o prefixo 66h."]));
            var low = new List<string> { $"Escrever em {b} preserva os bits 63–8 de {q}." };
            if (!legacy)
                low.Add(ext ? $"{b} aparece como {q}L nos manuais da Intel." :
                    $"{b} só existe em modo 64 bits e exige prefixo REX: sem REX a mesma codificação seria " +
                    (b switch { "SIL" => "DH", "DIL" => "BH", "BPL" => "CH", _ => "AH" }) + ".");
            Add(new RegInfo(b, 8, 0, q, RegKind.Gpr, $"bits 7–0 de {q} (BYTE)", low));
            if (h != null)
                Add(new RegInfo(h, 8, 8, q, RegKind.Gpr, $"bits 15–8 de {q} (byte alto legado)",
                    [$"Escrever em {h} preserva os outros bits de {q}.",
                     $"Não pode aparecer numa instrução com prefixo REX (operando de 64 bits, R8–R15 ou SIL/DIL/BPL/SPL): mov {h.ToLowerInvariant()}, r8b não existe."]));
        }

        for (int n = 0; n < 32; n++)
        {
            string z = $"ZMM{n}", y = $"YMM{n}", x = $"XMM{n}";
            bool hi = n >= 16;
            string avail = hi ? "Registradores 16–31 só existem com AVX-512 (codificação EVEX)." : "";
            string win = n < 4 ? $"Win64: {n + 1}º argumento float/double" + (n == 0 ? " e retorno" : "") + "; volátil."
                : n < 6 ? "Win64: volátil." : n < 16 ? "Win64: XMM6–XMM15 são preservados pela função chamada (só os 128 bits baixos)." : "Win64: volátil.";
            string sysv = n < 8 ? $"SysV: {n + 1}º argumento float/double" + (n < 2 ? " e retorno" : "") + "; volátil." : "SysV: volátil.";
            Add(new RegInfo(z, 512, 0, z, RegKind.Vector, "registrador vetorial de 512 bits (AVX-512)",
                [.. new[] { "ZMM0–ZMM31 com AVX-512; contém YMM" + n + " e XMM" + n + " nos bits baixos.", avail }.Where(s => s.Length > 0)]));
            Add(new RegInfo(y, 256, 0, z, RegKind.Vector, $"bits 255–0 de {z} (AVX)",
                [.. new[] { $"Escrita VEX em {y} zera os bits acima de 255.", avail }.Where(s => s.Length > 0)]));
            Add(new RegInfo(x, 128, 0, z, RegKind.Vector, $"bits 127–0 de {z} (SSE)",
                [.. new[] { $"Escrita VEX (vaddps xmm…) em {x} zera os bits acima de 127; escrita SSE legada (addps) preserva, e misturar as duas sem vzeroupper custa caro.",
                    "movaps/movdqa com memória exigem endereço alinhado em 16 bytes (é o crash de alinhamento que o asmdbg explica).",
                    win, sysv, avail }.Where(s => s.Length > 0)]));
        }
        for (int k = 0; k < 8; k++)
            Add(new RegInfo($"K{k}", 64, 0, $"K{k}", RegKind.Mask, "registrador de máscara (opmask) do AVX-512",
                [.. new[] { "Cada bit habilita (1) ou desliga (0) um elemento da operação vetorial.",
                    k == 0 ? "K0 não pode ser usado como máscara de escrita: na codificação, k0 significa \"sem máscara\"." : "" }.Where(s => s.Length > 0)]));
        Add(new RegInfo("MXCSR", 32, 0, "MXCSR", RegKind.Mxcsr, "controle e estado do SSE",
            ["Bits 5–0: flags de exceção (IE, DE, ZE, OE, UE, PE). Bit 6: DAZ. Bits 12–7: máscaras das exceções.",
             "Bits 14–13: arredondamento (00 = mais próximo, 01 = para baixo, 10 = para cima, 11 = truncar). Bit 15: FZ (flush to zero).",
             "Valor padrão 0x1F80 (todas as exceções mascaradas). Lido/gravado com stmxcsr/ldmxcsr."]));
        Add(new RegInfo("RIP", 64, 0, "RIP", RegKind.Ip, "ponteiro de instrução",
            ["Endereço da próxima instrução; só muda por jmp/call/ret/exceções.",
             "Endereçamento relativo a RIP: [rel simbolo] (ou default rel) gera código independente de posição."]));
        Add(new RegInfo("RFLAGS", 64, 0, "RFLAGS", RegKind.Flags, "flags de estado e controle",
            ["CF (0) carry · PF (2) paridade · AF (4) carry auxiliar · ZF (6) zero · SF (7) sinal · TF (8) passo a passo · IF (9) interrupções · DF (10) direção · OF (11) overflow.",
             "A ABI exige DF = 0 em todo call e ret: depois de std, faça cld (regra ABI003 do asmdbg).",
             "O gdb mostra como eflags (os 32 bits baixos; os altos são reservados)."]));
        foreach (var s in Segments)
            Add(new RegInfo(s, 16, 0, s, RegKind.Segment, "seletor de segmento (16 bits)",
                [s is "FS" or "GS"
                    ? $"Em 64 bits a base de {s} ainda vale e aponta dados por thread: " + (s == "GS" ? "no Windows x64, GS aponta para o TEB (gs:[0x30] guarda o endereço dele)." : "no Linux x86-64, FS é a base do TLS.")
                    : $"Em modo 64 bits a base de {s} é tratada como 0 (memória plana)."]));
        var crText = new Dictionary<string, string>
        {
            ["CR0"] = "Liga modo protegido (PE), paginação (PG), proteção de escrita (WP) e outros controles.",
            ["CR2"] = "Endereço linear que causou o último page fault.",
            ["CR3"] = "Endereço físico da tabela de páginas de nível mais alto do processo.",
            ["CR4"] = "Habilita extensões (PAE, OSFXSR/OSXMMEXCPT para SSE, OSXSAVE para AVX, SMEP/SMAP…).",
            ["CR8"] = "Prioridade de tarefa (TPR) do controlador de interrupções; só em 64 bits.",
        };
        foreach (var c in Controls)
            Add(new RegInfo(c, 64, 0, c, RegKind.Control, "registrador de controle (privilegiado)",
                [crText[c], "Só acessível no anel 0 (kernel); um programa comum não lê nem grava. CR1 é reservado."]));
        foreach (var d in Debugs)
            Add(new RegInfo(d, 64, 0, d, RegKind.Debug, "registrador de depuração (privilegiado)",
                [d switch
                {
                    "DR6" => "Estado: qual breakpoint de hardware disparou.",
                    "DR7" => "Controle: liga cada DR0–DR3 e define tipo (execução/escrita/leitura) e tamanho.",
                    _ => "Endereço de um dos 4 breakpoints de hardware.",
                },
                 "Os watchpoints de hardware do asmdbg (aba Memória → vigiar) usam estes registradores pelo gdb; por isso são no máximo 4.",
                 "DR4/DR5 são apelidos de DR6/DR7."]));
        for (int i = 0; i < 8; i++)
            Add(new RegInfo($"ST({i})", 80, 0, $"ST({i})", RegKind.X87, "pilha do x87 (80 bits, precisão estendida)",
                ["ST(0) é o topo da pilha; fld empilha, fstp desempilha.",
                 $"MM{i} (MMX) é um apelido dos 64 bits baixos do registrador físico do x87.",
                 "long double: 80 bits no x87 na SysV e no MinGW; no MSVC long double = double (SSE)."]));
    }

    private static void Abi(string reg, string win64, string sysv) => _abi[reg] = (win64, sysv);

    private static void Add(RegInfo r) => _all[r.Name] = r;

    /// <summary>Aceita maiusculas/minusculas, "st0" e "r8l" (nome da AMD para R8B).</summary>
    public static RegInfo? Find(string name)
    {
        name = name.Trim();
        if (_all.TryGetValue(name, out var r)) return r;
        var m = System.Text.RegularExpressions.Regex.Match(name, @"^st\s*\(?\s*([0-7])\s*\)?$", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
        if (m.Success) return _all[$"ST({m.Groups[1].Value})"];
        m = System.Text.RegularExpressions.Regex.Match(name, @"^r(\d+)l$", System.Text.RegularExpressions.RegexOptions.IgnoreCase);
        if (m.Success && _all.TryGetValue($"R{m.Groups[1].Value}B", out r)) return r;
        if (name.Equals("EFLAGS", StringComparison.OrdinalIgnoreCase) || name.Equals("FLAGS", StringComparison.OrdinalIgnoreCase)) return _all["RFLAGS"];
        return null;
    }

    /// <summary>Todos os nomes que compartilham bits (RAX, EAX, AX, AH, AL), maior primeiro.</summary>
    public static List<RegInfo> Family(string name)
    {
        var r = Find(name);
        if (r == null) return [];
        return [.. _all.Values.Where(x => x.Parent == r.Parent).OrderByDescending(x => x.Bits).ThenByDescending(x => x.Lo)];
    }

    /// <summary>Papel na ABI (Win64, SysV) do registrador pai, se houver.</summary>
    public static (string Win64, string SysV)? AbiOf(RegInfo r) => _abi.TryGetValue(r.Parent, out var a) ? a : null;

    /// <summary>Valor do nome dentro do valor do pai (AH de 0x1234 = 0x12).</summary>
    public static ulong Slice(RegInfo r, ulong parentValue) =>
        r.Bits >= 64 ? parentValue >> r.Lo : (parentValue >> r.Lo) & ((1UL << r.Bits) - 1);

    /// <summary>Nome do valor que o gdb manda para o pai (rax, rip, eflags, cs…), ou null se nao vem.</summary>
    public static string? GdbName(RegInfo r) => r.Kind switch
    {
        RegKind.Gpr or RegKind.Ip or RegKind.Segment => r.Parent.ToLowerInvariant(),
        RegKind.Flags => "eflags",
        _ => null,
    };

    /// <summary>Largura -> cor do mapa (64 azul, 32 verde, 16 roxo, 8 laranja; vetores por largura).</summary>
    public static Color ColorOf(int bits) => bits switch
    {
        64 => Theme.Rgb(0x4d8dff),
        32 => Theme.Rgb(0x3dffb0),
        16 => Theme.Rgb(0xb07bff),
        8 => Theme.Rgb(0xffa04d),
        512 => Theme.Rgb(0x4d8dff),
        256 => Theme.Rgb(0xb07bff),
        128 => Theme.Rgb(0x3ddfc8),
        _ => Theme.Acc2,
    };
}
