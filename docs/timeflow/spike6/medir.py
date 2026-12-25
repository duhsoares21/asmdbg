"""FX6: roda alvo.exe + captura.exe e compara, por imagem, o frame mostrado com o de cada regra.

    python medir.py PASTA_DOS_EXES SAIDA.jsonl CASO...

CASO = metodo:janela:fps:trabalho_ms:onde, ex. wgc:d3d:144:0:topo (onde: topo, fundo ou coberta).
Regras (erro = frame marcado - frame mostrado): volta = contador na volta da captura (o TimeFlow de
hoje); marca = ultimo frame que COMECOU ate a hora; pinta = ultimo que ACABOU de pintar ate a hora.
A hora e a informada pelo Windows menos um ciclo da tela (WGC), ou a da volta (PrintWindow).
"""
import bisect
import json
import os
import subprocess
import sys
import time
from collections import Counter

REFRESH_MS = float(os.environ.get("FX6_CICLO_MS", 1000 / 144))
count = 0


def run(folder, method, mode, fps, work, where, seconds=2.5, rate=None, interval="1", border="semborda"):
    global count
    count += 1
    name = f"Local\\fx6-{os.getpid()}-{count}-{int(time.time())}"
    csv = f"{folder}/{method}_{mode}_{fps}_{work}_{where}_{os.getpid()}_{count}.csv"
    if rate is None:
        rate = 60 if method == "pw" else 0
    target = [f"{folder}/alvo.exe", name, mode, str(fps), str(work), str(seconds + 3)]
    processes = [subprocess.Popen(target + (["topo"] if where == "topo" else []), stderr=subprocess.DEVNULL)]
    if where == "coberta":
        processes.append(subprocess.Popen([f"{folder}/alvo.exe", name, "cobre", "0", "0", str(seconds + 4)]))
    try:
        time.sleep(0.8)
        done = subprocess.run([f"{folder}/captura.exe", name, method, str(rate), str(seconds), csv, border]
                              + ([interval] if interval else []), capture_output=True, text=True,
                              timeout=seconds + 30)
    finally:
        for process in processes:
            process.kill()
            process.wait()
    try:
        got = json.loads(done.stdout)
    except ValueError:
        got = {"erro": done.stdout + done.stderr + f" saida {done.returncode}"}
    got.update(metodo=method, janela=mode, fps=fps, trabalho=work, onde=where, pedida=rate,
               intervalo=interval, csv=csv)
    return got


def quantiles(values):
    values = sorted(values)
    return [round(values[min(len(values) - 1, int(len(values) * f))], 2) for f in (0, .05, .5, .95, 1)] if values else []


def analyse(got):
    if got.get("erro"):
        return got
    frames = [list(map(int, line.split(","))) for line in open(got["csv"] + ".frames")]
    began = [f[1] for f in frames]
    shown = [f[2] for f in frames]
    images = [list(map(int, line.split(","))) for line in open(got["csv"]).read().splitlines()[1:]]
    good = [i for i in images if 0 < i[4] <= len(frames)]
    if not good:
        return dict(got, erro="nenhuma imagem com a cor do alvo")
    is_wgc = got["metodo"] == "wgc"
    when = [i[3] - REFRESH_MS * 1e4 if is_wgc else i[1] for i in good]

    def rule(table, times):
        errors = Counter(bisect.bisect_right(table, t) - i[4] for t, i in zip(times, good))
        return {str(k): round(100 * v / len(good), 1) for k, v in sorted(errors.items())}

    got.update(
        n=len(good), sem_cor=len(images) - len(good), recorte_errado=sum(i[6] < 4 for i in good),
        por_segundo=round(len(good) / got["segundos"], 1),
        custo_ms=quantiles([(i[2] - i[0]) / 1e4 for i in good]),
        idade_ms=quantiles([((i[3] or i[1]) - shown[i[4] - 1]) / 1e4 for i in good]),
        hora_menos_chegada_ms=quantiles([(i[3] - i[1]) / 1e4 for i in good]) if is_wgc else None,
        volta=rule(began, [i[2] for i in good]), chegada=rule(began, [i[1] for i in good]),
        marca=rule(began, when), pinta=rule(shown, when), pinta_chegada=rule(shown, [i[1] for i in good]))
    return got


if __name__ == "__main__":
    folder, out, *cases = sys.argv[1:]
    for case in cases:
        method, mode, fps, work, where = case.split(":")
        got = analyse(run(folder, method, mode, float(fps), float(work), where))
        with open(out, "a", encoding="utf-8") as file:
            file.write(json.dumps(got) + "\n")
