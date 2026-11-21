import sys
from pathlib import Path

# Permite "import corpus_lib" e "import asmdbg" sem instalar o pacote.
sys.path.insert(0, str(Path(__file__).parent))
sys.path.insert(0, str(Path(__file__).parent.parent))
