import sys
from pathlib import Path

# Programa depurado sem console proprio nos testes (sem janelas abrindo); os testes da E3 ligam.
import os  # noqa: E402

os.environ["ASMDBG_NEW_CONSOLE"] = "0"

# Permite "import corpus_lib" e "import asmdbg" sem instalar o pacote.
sys.path.insert(0, str(Path(__file__).parent))
sys.path.insert(0, str(Path(__file__).parent.parent))


# ---------------------------------------------------------------- documentacao offline (D1-D4)
import shutil  # noqa: E402
import urllib.request  # noqa: E402

import pytest  # noqa: E402


def _real_archive(src):
    """Arquivo da fonte ja baixado (pasta da documentacao ou a padrao), com o SHA256 certo."""
    from asmdbg.docs import sources

    for folder in (sources.docs_dir(), Path.home() / "AppData" / "Local" / "asmdbg" / "docs"):
        z = folder / "downloads" / src.filename
        if src.files:   # fonte em arquivos soltos: a pasta, se todos estiverem certos
            if all((z / rel).exists() and sources.sha256_file(z / rel) == sha for _, rel, sha in src.files):
                return z
        elif z.exists() and sources.sha256_file(z) == src.sha256:
            return z
    return None


@pytest.fixture(scope="session")
def real_index(tmp_path_factory):
    """Indice real com todas as fontes ja baixadas (build offline, sem rede), uma vez por sessao."""
    from asmdbg.docs import build as docs_build
    from asmdbg.docs import index as docs_index
    from asmdbg.docs import sources

    found = {k: _real_archive(s) for k, s in sources.SOURCES.items()}
    found = {k: v for k, v in found.items() if v is not None}
    if "nasm" not in found:
        pytest.skip("manual do NASM nao baixado (rode 'asmdbg docs build')")
    folder = tmp_path_factory.mktemp("docs")
    (folder / "downloads").mkdir()
    for z in found.values():
        if z.is_dir():
            shutil.copytree(z, folder / "downloads" / z.name)
        else:
            shutil.copy(z, folder / "downloads" / z.name)

    def no_net(*a, **k):
        raise AssertionError("o build offline tentou usar a rede")

    orig = urllib.request.urlopen
    urllib.request.urlopen = no_net
    try:
        info = docs_build.build(folder, only=list(found), offline=True, progress=lambda *_: None)
    finally:
        urllib.request.urlopen = orig
    idx = docs_index.DocsIndex(Path(info["path"]))
    yield idx
    idx.close()
