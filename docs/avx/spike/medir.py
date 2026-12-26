"""CM8a: python docs/avx/spike/medir.py [PARADAS]  (saida em build/avx-spike)."""
import json, os, re, subprocess, sys, time
from pathlib import Path

AQUI = Path(__file__).parent
SAIDA = AQUI.parents[2] / "build" / "avx-spike"
FERRAMENTAS = Path(os.environ["LOCALAPPDATA"]) / "asmdbg" / "toolchain"
MINGW = FERRAMENTAS / "mingw-16.2.0-r3" / "bin"
os.environ["PATH"] = f"{MINGW};{os.environ['PATH']}"
M32 = 0xFFFFFFFF


def valor(semente, i):
    x = (semente * 2654435761 + i * 40503 + 1) & M32
    x ^= x >> 15; x = x * 2246822519 & M32
    x ^= x >> 13; x = x * 3266489917 & M32
    return x ^ x >> 16


def esperado(semente, soma=False):
    t = [valor(semente, i) for i in range(128)]
    if soma:
        t[24:32] = [(a + b) & M32 for a, b in zip(t[8:16], t[16:24])]
    return ["".join(f"{v:08x}" for v in reversed(t[8 * n:8 * n + 8])) for n in range(16)]


def compilar():
    SAIDA.mkdir(parents=True, exist_ok=True)
    nasm = next(FERRAMENTAS.glob("nasm-*/**/nasm.exe"))
    subprocess.run([nasm, "-f", "win64", AQUI / "alvo.asm", "-o", SAIDA / "alvo.obj"], check=True)
    gcc = [MINGW / "gcc.exe", "-std=c23", "-O1", "-g", "-Wall", "-Wextra", "-D_WIN32_WINNT=0x0A00"]
    subprocess.run([*gcc, AQUI / "alvo.c", SAIDA / "alvo.obj", "-o", SAIDA / "alvo.exe"], check=True)
    subprocess.run([*gcc, AQUI / "ler.c", "-o", SAIDA / "ler.exe"], check=True)


class Gdb:
    def __init__(self, *argumentos):
        self.p = subprocess.Popen([MINGW / "gdb.exe", "-q", "-nx", "--interpreter=mi3", "alvo.exe"],
                                  stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, cwd=SAIDA, text=True, encoding="utf-8")
        self.n = 0
        self("-gdb-set mi-async on")
        self("-gdb-set disable-randomization off")
        self("-exec-arguments " + " ".join(argumentos))

    def linha(self):
        texto = self.p.stdout.readline()
        if not texto:
            raise RuntimeError("gdb terminou")
        return texto

    def __call__(self, comando):
        self.n += 1
        self.p.stdin.write(f"{self.n}{comando}\n"); self.p.stdin.flush()
        while True:
            texto = self.linha()
            if texto.startswith(f"{self.n}^"):
                return texto

    def parar(self, comando=None):
        if comando:
            r = self(comando)
            assert "^running" in r or "^done" in r, r
        while not (texto := self.linha()).startswith("*stopped"):
            pass
        return texto

    def threads(self):
        r = self("-thread-info")
        lista = {i: (int(p), int(t, 0)) for i, p, t in
                 re.findall(r'id="(\d+)",target-id="Thread (\d+)\.(0x[0-9a-f]+)', r)}
        atual = re.search(r'current-thread-id="(\d+)"', r)[1]
        return lista, atual, r

    def fim(self):
        self.p.stdin.write("kill\n-gdb-exit\n"); self.p.stdin.flush()
        self.p.wait(10)


def ler(pid, tid, n=1):
    r = subprocess.run([SAIDA / "ler.exe", str(pid), str(tid), str(n)], capture_output=True, text=True)
    return json.loads(r.stdout)


def ymm(e):
    altos = e["ymm_h"] if e["presentes"] & 4 else ["0" * 32] * 16
    return [a + b for a, b in zip(altos, e["xmm"])]


def laco(paradas):
    g = Gdb("loop", str(paradas))
    for nome in ("parada", "depois_da_soma", "zerado", "sem_avx"):
        g(f"-break-insert *{nome}")
    conta = {}
    fora = []
    for r in range(paradas):
        for nome in ("parada", "depois_da_soma", "zerado", "sem_avx"):
            g.parar("-exec-run" if r == 0 and nome == "parada" else "-exec-continue")
            lista, atual, _ = g.threads()
            e = ler(*lista[atual])
            certo = esperado(r, nome != "parada")
            if nome == "zerado":
                certo = ["0" * 32 + v[32:] for v in certo]
            if nome == "sem_avx":
                certo = ["0" * 64] * 16
            ok = ymm(e) == certo
            pc = int(re.search(r'value="(0x[0-9a-f]+)', g("-data-list-register-values x 16"))[1], 0)
            c = conta.setdefault(nome, {"paradas": 0, "certas": 0, "rip_a_mais": {}, "altos_sem_escrever": 0,
                                         "presentes": {}})
            c["paradas"] += 1; c["certas"] += ok
            c["rip_a_mais"][e["rip"] - pc] = c["rip_a_mais"].get(e["rip"] - pc, 0) + 1
            c["altos_sem_escrever"] += e["ymm_h"][9] == "aa" * 16
            c["presentes"][e["presentes"]] = c["presentes"].get(e["presentes"], 0) + 1
            if not ok and len(fora) < 3:
                fora.append((nome, r, ymm(e)[:4], certo[:4]))
    tempo = ler(*lista[atual], 20000)["us"]
    print("gdb $ymm9:", g('-data-evaluate-expression "$ymm9"').strip())
    print("estado:", {k: v for k, v in e.items() if k in ("ligados", "tamanho", "bytes", "pedir_avx512")})
    g.parar("-exec-continue")
    g.fim()
    print("laco:", json.dumps(conta), "us por leitura:", tempo, "fora:", fora)
    print("o programa conferiu os proprios YMM (rodadas, erros):", (SAIDA / "alvo.txt").read_text().strip())


def passo():
    g = Gdb("loop", "1")
    g("-break-insert *parada")
    g.parar("-exec-run")
    lista, atual, _ = g.threads()
    antes = ymm(ler(*lista[atual])) == esperado(0)
    g.parar("-exec-step-instruction")
    print("stepi sobre vpaddd: antes", antes, "depois", ymm(ler(*lista[atual])) == esperado(0, True))
    g.fim()


def threads():
    g = Gdb("threads", "1")
    g("-break-insert *parada")
    g.parar("-exec-run")
    lista, atual, texto = g.threads()
    for i, (pid, tid) in lista.items():
        e = ler(pid, tid)
        v = ymm(e)
        print(f"thread {i}{'*' if i == atual else ''}: principal={v == esperado(0)} "
              f"outra={v == esperado(1000000)} presentes={e['presentes']}")
    print("mesma leitura 200 vezes na outra thread:",
          all(ymm(ler(*lista[i])) == esperado(1000000) for i in lista
              if ymm(ler(*lista[i])) == esperado(1000000) for _ in range(200)))
    g.fim()


def pausa():
    g = Gdb("espera", "1")
    g("-break-insert *parada")
    g.parar("-exec-run")
    # a principal fica esperando a outra, que gira; pausar com o programa rodando
    g("-exec-continue")
    time.sleep(1)
    print("pausa:", g.parar("-exec-interrupt").strip()[:160])
    lista, atual, _ = g.threads()
    antes = {i: ler(*lista[i])["rip"] for i in lista}
    time.sleep(1)
    print("ninguem andou em 1 s:", antes == {i: ler(*lista[i])["rip"] for i in lista})
    for i, (pid, tid) in lista.items():
        e = ler(pid, tid)
        print(f"thread {i}{'*' if i == atual else ''}: outra={ymm(e) == esperado(1000000)} "
              f"presentes={e['presentes']}")
    g.fim()


def queda():
    g = Gdb("cair")
    s = g.parar("-exec-run")
    lista, atual, _ = g.threads()
    e = ler(*lista[atual])
    print("queda:", re.search(r'signal-name="(\w+)"', s)[1], "valores", ymm(e) == esperado(7))
    g.fim()


if __name__ == "__main__":
    compilar()
    laco(int(sys.argv[1]) if len(sys.argv) > 1 else 100)
    passo(); threads(); queda(); pausa()
