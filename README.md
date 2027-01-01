# metamorphic_engine

Moteur métamorphique **x86-64** (analyse CFG/liveness + ré-encodage/relocalisation via **Zydis**) fourni sous forme de bibliothèque statique (`libmetamorph.a`) et d'outil CLI (`metamorph`).

Supporte les binaires **ELF64 (`x86_64`)** (Linux), **Mach-O 64 (`x86_64`)** (macOS) ainsi que les buffers de code machine brut en mémoire.

## Passes de mutation

1. **Register Renaming** : renommage intra-bloc et inter-blocs (def-use web) des registres caller-saved avec respect de l'ABI System V AMD64 et des opérandes implicites.
2. **Instruction Substitution** : remplacements sémantiquement équivalents (`xor` ↔ `sub`, `inc` ↔ `add 1`, `test` ↔ `or`) conditionnés à la liveness de `RFLAGS`.
3. **Instruction Reordering** : permutation d'instructions adjacentes indépendantes (RAW/WAR/WAW, `RFLAGS`, mémoire).
4. **Dead Code Insertion** : insertion d'opérations neutres sur des registres morts (actif uniquement sur buffer de code brut avec `fit_in_place = false` ; désactivé sur ELF64/Mach-O 64 réécrits *in-place* pour préserver la taille du binaire).

> **Note sur la taille des binaires** : sur ELF64 et Mach-O 64, la réécriture s'effectue *in-place* (`fit_in_place = true`) : la taille du fichier de sortie reste identique à celle de l'entrée et chaque fonction reste dans son créneau d'origine (les fonctions qui dépassent sont annulées). Sur un buffer de code brut (`meta_mutate_code`), le code est ré-encodé et relocalisé dans un nouveau buffer `mmap` et peut grandir librement.

## Build

```sh
git submodule update --init --recursive
make
```

Produit `libmetamorph.a` et le binaire `metamorph` (`make clean`, `make fclean`, `make re`).

## Utilisation CLI

```sh
./metamorph <input_bin> <output_bin> [options]
```

Options :
- `-q`, `--quiet` : désactive tout affichage
- `--only-diff` : n'affiche que le `Mutated Control Flow Graph` et le résumé
- `--show-cfg` / `--show-muts` : ajoute le CFG initial / les traces `Mutating Block`
- `--no-regs` / `--no-banner` : masque l'analyse registres / la bannière
- `--log-all` : affiche toutes les sections
- `--seed <N>` : graine RNG
- `--rate <0-100>` : intensité de mutation (défaut : 100)
- `--stats` : affiche les métriques de mutation
- `--no-rename`, `--no-sub`, `--no-reord`, `--no-junk` : désactive une passe spécifique
- `-h`, `--help` : aide

## Utilisation en bibliothèque (`includes/metamorph.h`)

Lier directement avec `libmetamorph.a` (`-I includes`, Zydis est embarqué dans l'archive). Voir la [documentation complète de l'API](documentation.md).

```c
#include "metamorph.h"

MetaOptions opts = meta_default_options();
opts.seed = 42;
opts.mutation_rate = 80;
opts.verbose = true;

/* 1. Mutation d'un binaire ELF64 / Mach-O sur disque (+ stats) */
MetaStats stats;
char err[256];
MetaStatus st = meta_mutate_file_ex("input.elf", "output.elf", &opts, &stats, err, sizeof(err));

/* 2. Mutation d'un binaire déjà chargé en mémoire */
MetaResult bin_res = meta_mutate_binary_buffer(buf, buf_size, &opts);
meta_free_result(&bin_res);

/* 3. Analyse seule ou mutation d'un buffer de code x86-64 brut */
MetaResult info = meta_analyze_code(code, code_size, &opts);
MetaResult code_res = meta_mutate_code(code, code_size, &opts);
// ((void (*)(void))code_res.data)();
meta_free_result(&code_res);
```

## Tests

```sh
python3 tests/run_pipeline.py          # Programmes C (-O0/-O2, Gen-1 & Gen-2)
python3 tests/run_system_pipeline.py   # Binaires système (echo, cat, ls, cp, mv, wc, sort)
```
