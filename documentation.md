# `libmetamorph` — Documentation de référence (API C)

Version : `1.1.0` (`METAMORPH_VERSION_MAJOR.MINOR.PATCH`)  
En-tête public : [`includes/metamorph.h`](includes/metamorph.h)  
Architecture cible : **x86-64** (ELF64 sous Linux, Mach-O 64 sous macOS, et buffers de code machine brut).

---

## Table des matières

1. [Vue d'ensemble et fonctionnement interne](#1-vue-densemble-et-fonctionnement-interne)
2. [Compilation et édition de liens](#2-compilation-et-édition-de-liens)
3. [Énumérations et types](#3-énumérations-et-types)
4. [Référence des fonctions](#4-référence-des-fonctions)
5. [Gestion mémoire et cycle de vie](#5-gestion-mémoire-et-cycle-de-vie)
6. [Exemples complets](#6-exemples-complets)
7. [Limites connues et sûreté](#7-limites-connues-et-sûreté)

---

## 1. Vue d'ensemble et fonctionnement interne

`libmetamorph` applique des transformations métamorphiques sémantiquement équivalentes sur du code machine x86-64 sans nécessiter le code source :

1. **Découverte des fonctions et construction du CFG** :
   - **ELF64** : lecture de `e_entry`, des symboles `STT_FUNC` (`SHT_SYMTAB` / `SHT_DYNSYM`), et fallback par scan des cibles de `CALL` internes dans `.text` pour les binaires strippés.
   - **Mach-O 64** : lecture de `LC_MAIN` et décodage ULEB128 de `LC_FUNCTION_STARTS` dans `__TEXT,__text`.
   - **Buffer brut** : points d'entrée fournis via `entry_offsets` (ou `0` par défaut).
   - Découpage en blocs de base disjoints (passe de découverte des *leaders*).
2. **Analyse de flux de données (Liveness)** :
   - Calcul `GEN`/`KILL` et propagation itérative `LIVE-IN`/`LIVE-OUT` pour les registres généraux (GPR 64-bit avec prise en compte des écritures partielles 8/16-bit vs 32/64-bit) et `RFLAGS`.
   - Modélisation de l'ABI System V AMD64 (`CALL` et tail-calls `JMP`, opérandes cachés `DIV`/`MUL`/`RET`/`PUSH`/`POP`, incompatibilité `AH/BH/CH/DH` avec `REX`).
3. **Passes de mutation** :
   - **Register Renaming** : renommage intra-bloc et inter-blocs (def-use web) des registres caller-saved.
   - **Instruction Substitution** : `xor r, r` ↔ `sub r, r`, `inc r` ↔ `add r, 1`, `test r, r` ↔ `or r, r` (selon la liveness de `RFLAGS`).
   - **Instruction Reordering** : permutation d'instructions adjacentes indépendantes (RAW/WAR/WAW, `RFLAGS`, mémoire, non-GPR).
   - **Dead Code Insertion** : insertion d'opérations neutres sur registres morts (actif uniquement quand `fit_in_place == false`).
4. **Ré-encodage et relocalisation** :
   - Utilisation de `ZydisEncoder` avec boucle de convergence multi-passes pour recalculer les sauts (`rel8`/`rel32`), appels internes/externes et références `[rip + disp32]`.
   - **Mode *in-place* (`fit_in_place = true`)** : forcé automatiquement pour ELF64 et Mach-O 64 afin de préserver la taille du binaire et les offsets des sections.
   - **Mode relocalisé (`fit_in_place = false`)** : utilisé par défaut pour `meta_mutate_code`, alloue un buffer `mmap` exécutable (`PROT_READ | PROT_EXEC`).

---

## 2. Compilation et édition de liens

Compiler uniquement la bibliothèque statique :

```sh
make lib
```

Produit `libmetamorph.a` (Zydis est directement embarqué dans l'archive statique).

Lier un programme C externe avec `libmetamorph` :

```sh
cc -I includes votre_programme.c libmetamorph.a -o votre_programme
```

Sous macOS (Apple Silicon / Rosetta 2), compiler en x86-64 avec `-arch x86_64`.

---

## 3. Énumérations et types

### `MetaStatus`

Codes de retour de la bibliothèque :

| Valeur | Signification |
| :--- | :--- |
| `META_OK` | Succès (`0`). |
| `META_ERR_INVALID_ARG` | Argument invalide (pointeur `NULL`, taille nulle, etc.). |
| `META_ERR_IO` | Erreur d'ouverture, lecture ou écriture de fichier. |
| `META_ERR_UNSUPPORTED_FORMAT` | Format non supporté (attendu ELF64 ou Mach-O 64 x86-64). |
| `META_ERR_PARSE` | En-tête ou table de sections corrompue / invalide. |
| `META_ERR_MUTATION_FAILED` | Échec lors de la mutation ou du ré-encodage. |
| `META_ERR_OUT_OF_MEMORY` | Échec d'allocation mémoire. |

### `MetaFormat`

Format d'entrée / sortie :

| Valeur | Description |
| :--- | :--- |
| `META_FORMAT_AUTO` | Détection automatique (`\x7fELF` → ELF64, `0xFEEDFACF` → Mach-O 64). |
| `META_FORMAT_ELF64` | Force le parseur ELF64 (`x86_64`). |
| `META_FORMAT_MACHO64` | Force le parseur Mach-O 64 (`x86_64`). |
| `META_FORMAT_RAW_CODE` | Traite le buffer comme du code machine x86-64 brut. |

### `MetaLogFlags`

Bitmask de contrôle des sections affichées lorsque `verbose == true` :

| Flag | Description |
| :--- | :--- |
| `META_LOG_NONE` | Aucun affichage. |
| `META_LOG_BANNER` | Bannière ASCII. |
| `META_LOG_CFG` | Control Flow Graph initial. |
| `META_LOG_REGISTERS` | Register Usage Analysis (`GEN`/`KILL`/`LIVE`). |
| `META_LOG_MUTATIONS` | Trace par bloc (`Mutating Block *`). |
| `META_LOG_MUTATED_CFG` | Mutated Control Flow Graph (diff `[-]`/`[+]`). |
| `META_LOG_SUMMARY` | Lignes de résumé (taille, encodage, fichier écrit). |
| `META_LOG_DEFAULT` | `BANNER \| SUMMARY` (bannière et infos fonctionnelles uniquement). |
| `META_LOG_ALL` | Toutes les sections. |

### `MetaLogCallback`

```c
typedef void (*MetaLogCallback)(const char *msg, void *user_data);
```

Callback optionnel appelé pour chaque ligne de log de mutation lorsque `log_cb != NULL`.

### `MetaStats`

Métriques collectées lors de l'analyse et de la mutation :

```c
typedef struct {
    size_t functions_total;      /* Nombre de fonctions / slots détectés */
    size_t functions_mutated;    /* Fonctions effectivement mutées */
    size_t functions_reverted;   /* Fonctions annulées (dépassement ou jump table) */
    size_t blocks_total;         /* Nombre total de blocs de base dans le CFG */
    size_t regs_renamed;         /* Nombre de renommages de registres appliqués */
    size_t instrs_substituted;   /* Nombre de substitutions d'instructions */
    size_t instrs_reordered;     /* Nombre de permutations d'instructions */
    size_t junk_inserted;        /* Nombre d'instructions mortes insérées */
    size_t original_code_size;   /* Taille du code d'origine en octets */
    size_t mutated_code_size;    /* Taille du code muté en octets */
} MetaStats;
```

### `MetaOptions`

Structure de configuration (initialiser avec `meta_default_options()`) :

| Champ | Type | Défaut | Description |
| :--- | :--- | :--- | :--- |
| `seed` | `uint32_t` | `0` | Graine RNG (`0` = `time(NULL)`). |
| `verbose` | `bool` | `false` | Active l'affichage selon `log_flags`. |
| `log_flags` | `uint32_t` | `META_LOG_DEFAULT` | Bitmask `MetaLogFlags` des sections à afficher. |
| `enable_renaming` | `bool` | `true` | Active le renommage de registres. |
| `enable_substitution` | `bool` | `true` | Active la substitution d'instructions. |
| `enable_reordering` | `bool` | `true` | Active le réordonnancement d'instructions. |
| `enable_dead_code` | `bool` | `true` | Active l'insertion de dead code (si `!fit_in_place`). |
| `mutation_rate` | `uint8_t` | `100` | Intensité de mutation (`0` à `100` %). |
| `max_junk_per_block` | `uint8_t` | `1` | Nombre maximal d'instructions mortes par bloc. |
| `excluded_offsets` | `const uint64_t *` | `NULL` | Tableau d'offsets de blocs/fonctions à ignorer. |
| `excluded_count` | `size_t` | `0` | Nombre d'entrées dans `excluded_offsets`. |
| `log_cb` | `MetaLogCallback` | `NULL` | Callback de logs (prioritaire sur `stdout`). |
| `log_user_data` | `void *` | `NULL` | Pointeur utilisateur passé à `log_cb`. |
| `fit_in_place` | `bool` | `false` | Préserve les créneaux de fonctions *in-place*. |
| `resign_macho` | `bool` | `true` | Signature ad-hoc `codesign -s - -f` sous macOS. |
| `format` | `MetaFormat` | `META_FORMAT_AUTO` | Format du fichier ou buffer. |
| `runtime_base` | `uint64_t` | `0` | Adresse virtuelle de base (`0` = adresse du buffer). |
| `entry_offsets` | `const uint64_t *` | `NULL` | Offsets des points d'entrée (code brut). |
| `entry_count` | `size_t` | `0` | Nombre de points d'entrée (`0` = offset `0` seul). |

### `MetaResult`

Résultat retourné par les fonctions opérant sur buffer :

```c
typedef struct {
    MetaStatus status;          /* META_OK en cas de succès */
    uint8_t   *data;            /* Buffer résultant (exécutable si mmap) */
    size_t     size;            /* Taille utile en octets */
    bool       is_mmap;         /* Usage interne pour meta_free_result */
    size_t     alloc_size;      /* Usage interne pour munmap */
    MetaStats  stats;           /* Métriques d'analyse et de mutation */
    char       error_msg[256];  /* Message d'erreur si status != META_OK */
} MetaResult;
```

---

## 4. Référence des fonctions

### `meta_default_options`

```c
MetaOptions meta_default_options(void);
```

- **Rôle** : Retourne une structure `MetaOptions` initialisée avec les valeurs par défaut sûres.
- **Retour** : `MetaOptions` prête à être modifiée puis passée aux autres fonctions.

---

### `meta_print_banner`

```c
void meta_print_banner(void);
```

- **Rôle** : Affiche la bannière ASCII du moteur sur `stdout`.

---

### `meta_status_string`

```c
const char *meta_status_string(MetaStatus status);
```

- **Rôle** : Convertit un code `MetaStatus` en chaîne lisible (statique, ne pas libérer).
- **Paramètres** : `status` — code de statut retourné par l'API.
- **Retour** : Chaîne constante terminée par `\0`.

---

### `meta_mutate_file`

```c
MetaStatus meta_mutate_file(const char *input_path, const char *output_path,
                            const MetaOptions *opts, char *err_buf, size_t err_buf_size);
```

- **Rôle** : Lit un exécutable ELF64 ou Mach-O 64 depuis `input_path`, mute sa section de code et écrit le binaire résultant dans `output_path` (permissions `0755`).
- **Paramètres** :
  - `input_path` : chemin du binaire source (non `NULL`).
  - `output_path` : chemin du binaire de sortie (non `NULL`, doit être différent d'un binaire en cours d'exécution sous Linux).
  - `opts` : options (ou `NULL` pour les défauts).
  - `err_buf` : buffer optionnel recevant le message d'erreur (peut être `NULL`).
  - `err_buf_size` : taille de `err_buf`.
- **Retour** : `META_OK` ou code d'erreur `MetaStatus`.

---

### `meta_mutate_file_ex`

```c
MetaStatus meta_mutate_file_ex(const char *input_path, const char *output_path,
                               const MetaOptions *opts, MetaStats *stats_out,
                               char *err_buf, size_t err_buf_size);
```

- **Rôle** : Identique à `meta_mutate_file`, mais remplit également `*stats_out` si `stats_out != NULL`.

---

### `meta_mutate_binary_buffer`

```c
MetaResult meta_mutate_binary_buffer(const uint8_t *buf, size_t size, const MetaOptions *opts);
```

- **Rôle** : Mute un fichier binaire complet (ELF64 ou Mach-O 64) déjà chargé en mémoire, sans accès disque.
- **Paramètres** :
  - `buf` : pointeur vers les octets du fichier binaire.
  - `size` : taille totale du buffer en octets.
  - `opts` : options (ou `NULL` pour les défauts).
- **Retour** : `MetaResult`. En cas de succès (`res.status == META_OK`), `res.data` contient la copie mutée du binaire. L'appelant doit appeler `meta_free_result(&res)`.

---

### `meta_mutate_code`

```c
MetaResult meta_mutate_code(const uint8_t *code, size_t size, const MetaOptions *opts);
```

- **Rôle** : Analyse, mute et ré-encode un buffer de code machine x86-64 brut.
- **Paramètres** :
  - `code` : pointeur vers les instructions x86-64.
  - `size` : taille du code en octets.
  - `opts` : options (si `opts == NULL` ou `!opts->fit_in_place`, le buffer retourné est alloué via `mmap` avec `PROT_READ | PROT_EXEC` et directement exécutable).
- **Retour** : `MetaResult` avec `res.data`, `res.size` et `res.stats`. L'appelant doit appeler `meta_free_result(&res)`.

---

### `meta_analyze_code`

```c
MetaResult meta_analyze_code(const uint8_t *code, size_t size, const MetaOptions *opts);
```

- **Rôle** : Construit le CFG et calcule la liveness sur un buffer de code brut **sans effectuer aucune mutation ni émission de code**.
- **Retour** : `MetaResult` avec `res.data == NULL` et `res.stats` renseigné (`blocks_total`, `functions_total`, `original_code_size`).

---

### `meta_free_result`

```c
void meta_free_result(MetaResult *result);
```

- **Rôle** : Libère la mémoire possédée par `result` (`munmap` si alloué par `mmap`, `free` sinon) et remet ses champs de buffer à zéro. Sûr à appeler même si `result->data == NULL`.

---

## 5. Gestion mémoire et cycle de vie

- Tout `MetaResult` retourné avec `status == META_OK` et `data != NULL` **doit** être libéré via `meta_free_result(&res)`.
- Les buffers d'entrée (`buf`, `code`, `excluded_offsets`, `entry_offsets`) ne sont jamais modifiés ni libérés par la bibliothèque.
- **Thread-safety** : l'état interne du constructeur de CFG utilise un cache global statique et `rand()`/`srand()`. Les appels concurrents depuis plusieurs threads ne sont pas thread-safe sans synchronisation externe.

---

## 6. Exemples complets

### Exemple 1 : Mutation de fichier avec métriques et intensité à 60 %

```c
#include <stdio.h>
#include "metamorph.h"

int main(void) {
    MetaOptions opts = meta_default_options();
    opts.seed = 1337;
    opts.mutation_rate = 60;

    MetaStats stats = {0};
    char err[256] = {0};

    MetaStatus st = meta_mutate_file_ex("./app", "./app_mut", &opts, &stats, err, sizeof(err));
    if (st != META_OK) {
        fprintf(stderr, "Erreur (%s): %s\n", meta_status_string(st), err);
        return 1;
    }

    printf("Muté %zu/%zu fonctions (%zu renommages, %zu subst, %zu réord)\n",
           stats.functions_mutated, stats.functions_total,
           stats.regs_renamed, stats.instrs_substituted, stats.instrs_reordered);
    return 0;
}
```

### Exemple 2 : Mutation et exécution d'un buffer de code brut avec callback de logs

```c
#include <stdio.h>
#include <stdint.h>
#include "metamorph.h"

static void on_log(const char *msg, void *ud) {
    (void)ud;
    printf("[LOG] %s", msg);
}

int main(void) {
    /* xor eax, eax; mov ecx, 7; add eax, ecx; ret */
    uint8_t code[] = {0x31, 0xc0, 0xb9, 0x07, 0x00, 0x00, 0x00, 0x01, 0xc8, 0xc3};

    MetaOptions opts = meta_default_options();
    opts.seed = 42;
    opts.log_cb = on_log;

    MetaResult res = meta_mutate_code(code, sizeof(code), &opts);
    if (res.status != META_OK) {
        fprintf(stderr, "Erreur: %s\n", res.error_msg);
        return 1;
    }

    int (*fn)(void) = (int (*)(void))res.data;
    printf("Résultat: %d (taille %zu -> %zu)\n", fn(), sizeof(code), res.size);

    meta_free_result(&res);
    return 0;
}
```

---

## 7. Limites connues et sûreté

- Les fonctions contenant des **sauts indirects** (`jmp rax`, tables de saut `switch`) sont automatiquement restaurées à leurs octets d'origine (`functions_reverted`) pour éviter toute corruption de table de saut.
- Sur **ELF64 / Mach-O 64**, la réécriture reste *in-place* (`fit_in_place = true`) : `enable_dead_code` est désactivé sur les binaires complets et la taille du fichier de sortie reste identique à celle de l'entrée.
- Sur **macOS**, les binaires Mach-O modifiés sont re-signés ad-hoc (`codesign -s - -f`) si `resign_macho == true`.
