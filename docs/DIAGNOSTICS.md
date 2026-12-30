# Extension diagnostic : mémoire, crashs et CPU

État au 30 décembre 2026 : `memory info`, `memory read`, `memory watch`, `fs-heap info/read`
(côté serveur) et `monitor` sont implémentés et testés sur PC (serveur C hôte et CLI), puis
essayés sur console avec kaiHEN 1.0.0 et l’application OunceTube (F26–F28). `fs-heap info`
fonctionne ; `fs-heap read` est refusé par le kernel avec `0xd401` sur Switch 2 23.0.1 comme
le prévoit le test amont de kaiHEN (`ro/tests/code_patch_test.cpp:199-201`). La commande CLI
`fs-heap` est désactivée tant que kaiHEN n’expose pas de chemin de lecture du heap FS ; ses
routes HTTP et son code restent en place. `crash` est différé : les policies de kaiHEN 1.0.0
ne donnent pas `erpt:r` au plugin (`bsdsocket`) ni à HEN (`migration`), et la lecture des
rapports déposés par `creport` demande ce service. Le contrat ci-dessous garde cette réserve.

Ce document décrit l’extension après la V1. Le périmètre retenu est :

1. `memory info <address>` : région qui contient une adresse de l’application.
2. `memory read <address> <size> [dest]` : lecture d’une plage de l’application.
3. `memory watch start` / `stop` : lectures répétées d’une petite plage, enregistrées sur le PC.
4. `fs-heap info` / `read` : lecture ciblée du heap du processus FS (routes HTTP conservées,
   commande CLI désactivée).
5. `monitor` : charge CPU par cœur.
6. `crash list` / `crash latest` : rapports de crash de kaiHEN 1.0.0, différés.

Les accès mémoire portent sur l’application active connue de RO. Le heap de l’application reste
hors de portée. Le heap FS (`fs-heap`) est ajouté en lecture seule côté serveur ci-dessous ; sa
commande CLI est désactivée tant qu’un chemin de lecture n’existe pas. L’instrumentation du heap
d’un homebrew reste hors de cette extension.

## Réserves vérifiées dans les sources

- **Crash** : le plugin tourne avec la politique `bsdsocket` (`0400000000000012`), qui ne demande
  ni `erpt:r` ni `erpt:c`. HEN tourne avec la politique `migration` (`040000000000003a`), qui demande
  `erpt:c` mais pas `erpt:r`. Le rapport de `creport` est une pièce jointe déposée par `erpt:c` ;
  sa lecture demande `erpt:r`. Les commandes `crash` ne sont pas ajoutées tant que kaiHEN ne
  fournit pas un accès, ou que ce point n’est pas vérifié sur console.
- **Monitor** : les plugins kaiHEN 1.0.0 peuvent obtenir les cœurs 0 à 7 lorsqu’ils démarrent avec
  la politique `bsdsocket` et le runtime `libkaihen` 1.0.0. Une installation encore en protocole 14
  ne suffit pas. Le plugin doit indiquer les cœurs réellement disponibles et ne pas inventer une
  mesure pour les autres.
- **Mémoire** : `kaihenQueryApplicationMemory` interroge la région d’une adresse, sans énumérer
  toute la carte. `kaihenReadApplicationMemory` lit au plus 4 Mio dans une seule région autorisée.
  Les lectures peuvent être répétées sans suspendre l’application, mais un enregistrement n’est
  pas un instantané atomique.
- **Heap FS** : les commandes utilisent `henGetFilesystemProcess` puis `ouncehenQueryFsMemory`
  et `ouncehenReadFsHeap` sur `ro:dmnt`. Seules les zones `MemType_Heap`, `RW`, sans attributs
  sont candidates ; une plage doit rester dans une seule région et fait au plus 4 Mio. Le handle
  FS est emprunté à kaiHEN et refermé à chaque requête. Sur console (F28), `query` fonctionne
  mais `read` échoue avec `0xd401` : le kernel ne laisse pas mapper un heap FS avec
  `svcMapProcessMemory`. Le test amont de kaiHEN le note déjà pour l’écriture live. kaiHEN
  reçoit le handle de stockage candidat au bootstrap et l’utilise en interne pour LayeredFS et
  le game arming, mais le protocole HEN 15 ne le transmet pas aux plugins. Les routes HTTP
  restent en lecture seule et rendent cette erreur sans fichier partiel ; la commande CLI
  `fs-heap` renvoie `fs_heap_disabled` (code 1).

## CLI

Les adresses et les tailles acceptent un entier décimal ou hexadécimal avec le préfixe `0x`. Les
valeurs hors de la plage 64 bits et les arguments manquants sont des erreurs d’usage (code 2).
Les sorties binaires sont envoyées sur standard output uniquement quand une commande le prévoit.

### `memory info <address>`

Interroge la région de l’application qui contient `address`.

```sh
khtools memory info 0x0A804120
khtools memory info 0x0A804120 --json
```

La sortie texte indique la région, sa taille, son type, ses permissions et si la lecture est
autorisée. En JSON, les adresses et les tailles reste des chaînes décimales ou hexadécimales
cohérentes avec les conventions existantes ; il n’y a pas de conversion en nombre JavaScript
pour les valeurs 64 bits.

Erreurs distinctes : aucune application active, service mémoire indisponible, adresse non
mappée. Une erreur ne produit pas de région fictive.

### `memory read <address> <size> [dest]`

Lit exactement `size` octets à partir de `address`.

- Sans `dest`, affiche un hexdump sur standard output. La taille est limitée à 256 octets.
- Avec `dest`, écrit un fichier binaire. La taille maximale est de 4 Mio et la plage doit tenir
  dans une seule région lisible. Un fichier existant est refusé sans `--overwrite`.

```sh
khtools memory read 0x0A804120 64
khtools memory read 0x0A804120 4096 player-struct.bin
```

Une lecture partielle n’est jamais présentée comme réussie : si le serveur renvoie moins d’octets
que demandé, le fichier temporaire est supprimé et la commande échoue.

### `memory watch start --address <address> --size <size> [--interval <ms>]` et `memory watch stop [dest]`

`start` vérifie la première lecture avant d’annoncer le démarrage, puis lance un collecteur local
sur le PC qui demande la plage à chaque intervalle. Le plugin reste disponible pour les autres
commandes. Les échantillons ne sont pas stockés sur la carte SD.

- Intervalle : 100 à 60 000 ms, 500 ms par défaut.
- Taille : 1 à 65 536 octets, pour garder une trace lisible et un trafic raisonnable.
- Une seule session `memory watch` par console et par PC à la fois.

```sh
khtools memory watch start --address 0x0A804120 --size 16 --interval 250
# reproduire le phénomène sur la console
khtools memory watch stop changes.jsonl
```

Le fichier est du JSON Lines. Chaque ligne décrit un échantillon : temps écoulé depuis le début,
adresse, taille et contenu hexadécimal. Le résumé affiché par `stop` donne le nombre
d’échantillons, les octets modifiés et leurs valeurs initiale et finale. Sans `dest`, le nom est
horodaté dans le dossier courant. Un fichier existant est refusé sans `--overwrite`.

Si la console ne répond plus pendant l’enregistrement, les échantillons déjà reçus sont conservés
dans le fichier temporaire. `stop` enregistre le fichier disponible, signale la coupure et renvoie
le code 3 (résultat incomplet). Si aucune session n’existe, `stop` renvoie une erreur claire sans
créer de fichier.

### `fs-heap info <address>` et `fs-heap read <address> <size> [dest]` (CLI désactivée)

La commande CLI `fs-heap` renvoie `fs_heap_disabled` (code 1) et n’apparaît plus dans `--help`.
Le code du handler, le client console et les routes HTTP sont conservés pour le jour où kaiHEN
fournira un chemin de lecture du heap FS.

Côté HTTP, la lecture reste limitée au heap du processus FS (`0400000000000000`) : `info`
montre la région et indique si elle est lisible comme heap FS ; `read` renvoie les octets
demandés, au plus 4 Mio et dans une seule région. Une adresse non mappée, une région qui n’est
pas un heap lisible ou une plage traversant une frontière sont refusées. Aucune écriture n’est
exposée. Sur console, `info` fonctionne mais `read` renvoie actuellement `fs_heap_failed` avec
le résultat kernel `0xd401` (F28) : le mapping d’un heap FS est refusé par le kernel.

### `crash list` et `crash latest [dest]`

`--elf` est optionnel et local au PC : il sert à symboliser les adresses du rapport. Sans accès
`erpt:r`, les commandes ne sont pas exposées dans cette version ; le contrat sera complété
quand l’accès sera confirmé.

### `monitor [--interval <ms>] [--duration <ms>] [--jsonl]`

Affiche la charge CPU de chaque cœur pendant que la commande tourne. `--duration` arrête la
collecte après la durée demandée ; sans lui, la commande continue jusqu’à Ctrl-C. `--jsonl` écrit
un objet JSON par mesure, pour les scripts.

- Intervalle : 100 à 60 000 ms, 500 ms par défaut.
- La sortie texte n’utilise aucune séquence de contrôle du terminal.
- Les cœurs non disponibles sont signalés comme tels, pas comme une charge à zéro.
- Une erreur de permission ou de disponibilité de kaiHEN 1.0.0 est expliquée sans bloquer les
  autres commandes du plugin.

## Serveur et API

Le serveur reste séquentiel et sans authentification, comme le reste du plugin. Les nouvelles
routes sont en lecture seule et acceptent GET :

- `GET /api/v1/memory/info?address=<valeur>`
- `GET /api/v1/memory/read?address=<valeur>&size=<valeur>`
- `GET /api/v1/fs-heap/info?address=<valeur>`
- `GET /api/v1/fs-heap/read?address=<valeur>&size=<valeur>`
- `GET /api/v1/cpu`

Les erreurs utilisent le format JSON existant, avec un code distinct pour une requête invalide,
une absence d’application, une mémoire indisponible et une fonction non prise en charge.

`memory watch` n’ajoute pas de route serveur : le CLI interroge `memory/read` à chaque intervalle.
La collecte, l’horodatage et l’écriture du JSONL restent sur le PC, et une coupure réseau ne laisse
pas de thread bloqué dans le plugin.

Le serveur ne stocke aucune plage mémoire entre deux requêtes et ne crée pas de handle durable
vers l’application en dehors de la requête. Les handles obtenus pour une lecture sont fermés à la
fin, y compris en cas d’erreur.

## Tests PC et validation console

- Tests C hôtes : parsing des paramètres, bornes de taille, une seule région, erreur de mapping,
  fermeture des handles, réponse binaire exacte, et absence de succès sur lecture partielle.
- Tests CLI : adresses hexadécimales et décimales, tailles invalides, `--json`, refus d’écraser,
  collecte `watch` avec plusieurs échantillons et changement d’octets, coupure pendant `watch`,
  `monitor` avec un jeu de mesures simulé, refus `fs_heap_disabled`, et simulation du heap FS
  via les routes HTTP et le client console (`info/read`).
- Les tests PC ne prouvent pas l’accès réel de la console : ils doivent être séparés des essais
  sur console, et chaque résultat réel consigné dans `research/FINDINGS.md`.
- Aucun accès console sans accord explicite. Les limites (`erpt:r`, kaiHEN 1.0.0, permission des
  cœurs, `attach`) restent visibles dans l’aide des commandes.
