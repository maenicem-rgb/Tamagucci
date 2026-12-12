# Tamagucci — Le Sanctuaire 3D de SQL

![Langage C11](https://img.shields.io/badge/Langage-C11%20%2B%20POSIX-12241d?style=flat-square)
![Dépendances](https://img.shields.io/badge/D%C3%A9pendances-0%20lib%20externe-24684f?style=flat-square)
![Compilation](https://img.shields.io/badge/Compilation--Wall%20--Wextra%20--Werror-b6872d?style=flat-square)
![Rendu 3D](https://img.shields.io/badge/Rendu%203D-Micro--ASCII%20216%C3%9776%20(~18%20FPS)-0f172a?style=flat-square)

**Tamagucci** est une simulation complète de compagnon virtuel (**SQL**, un dragonnet autonome et évolutif) entièrement écrite en **C11 standard + POSIX** sans aucune bibliothèque externe. Le moteur C simule en continu le cycle de vie de la créature, calcule un monde **3D micro-ASCII en clair-obscur (`216×76` avec Z-buffer, ombres portées et reflets aquatiques temps réel)** et le diffuse en direct via un serveur HTTP/SSE intégré vers une **interface Web HTML/CSS** légère (sans JavaScript complexe).

![Aperçu du Sanctuaire 3D de SQL en mode Jour](docs/preview-day-jump.png)

## Démarrage rapide

Tapez les commandes **une ligne à la fois** (collées d'un bloc, la première ligne peut être avalée par le terminal).

**macOS** (une seule fois : `xcode-select --install`) **ou Linux** (une seule fois : `sudo apt install build-essential git`) :

```bash
git clone https://github.com/maenicem-rgb/Tamagucci.git
cd Tamagucci
make
./tamagucci
```

**Windows**, dans le terminal **« MSYS2 UCRT64 »** (installation de MSYS2 : section 6) :

```bash
pacman -S --needed git make mingw-w64-ucrt-x86_64-gcc
git clone https://github.com/maenicem-rgb/Tamagucci.git
cd Tamagucci
make
./tamagucci.exe
```

Ouvrez ensuite **http://127.0.0.1:8080** et laissez le terminal ouvert pendant la partie.

- Chaque lancement commence une **nouvelle partie** : l'œuf n'a pas encore éclos.
- Une fenêtre demande d'abord le **nom de votre Tamagucci**. Tant qu'il n'a pas de nom, le jeu reste en pause et l'œuf ne peut pas éclore.
- **Ctrl + C** dans le terminal quitte le jeu et sauvegarde la partie dans `save/tamagucci.sav`.
- Pour la reprendre au prochain lancement : `./tamagucci --continue` (ou `./tamagucci.exe --continue`).

---

## Sommaire

1. [Cahier des charges & Conformité](#1-cahier-des-charges--conformité)
2. [Galerie visuelle](#2-galerie-visuelle)
3. [Architecture globale & Organisation des fichiers](#3-architecture-globale--organisation-des-fichiers)
4. [Fonctionnement de la simulation de A à Z](#4-fonctionnement-de-la-simulation-de-a-à-z)
5. [Sous le capot : Moteur 3D, Serveur HTTP/SSE & Sauvegarde](#5-sous-le-capot--moteur-3d-serveur-httpsse--sauvegarde)
6. [Installation, Compilation & Lancement (macOS, Linux & Windows)](#6-installation-compilation--lancement-macos-linux--windows)
7. [Options CLI & Dépannage](#7-options-cli--dépannage)
8. [Équipe & Cadre du projet](#8-équipe--cadre-du-projet)

---

## 1. Cahier des charges & Conformité

### Énoncé officiel

> **Moteur de Tamagotchi / Compagnon Virtuel Collaboratif**
> - Une simulation de créature virtuelle. Le programme en C gère le cycle de vie de l'animal (*faim, énergie, bonheur, santé*) qui évolue au fil du temps. Les états et l'historique des actions de la créature sont enregistrés dans un fichier de sauvegarde structuré.
> - Interaction via la console ou via une interface Web dédiée (*HTML/CSS avec des animations CSS sans JS complexe*) qui affiche le compagnon, ses jauges et son humeur.

### Tableau de conformité point par point

| Exigence du cahier des charges | Implémentation dans Tamagucci | Fichiers concernés | Statut |
| :--- | :--- | :--- | :---: |
| **Programme en C pur** (sans bibliothèque tierce) | Moteur 100 % C11 standard + sockets POSIX (Winsock sous Windows) compilé avec `-Wall -Wextra -Werror -O2 -lm` | `Makefile`, `src/*.c`, `src/*.h` | ✅ |
| **Cycle de vie continu (4 jauges)** | *Faim*, *Énergie*, *Bonheur* et *Santé* (`0..100 %`) évoluant en temps réel selon l'heure, le sommeil, la météo et les soins ; gestion de la maladie et du départ à `0 %` de santé | `src/tamagucci.c` | ✅ |
| **Évolution au fil du temps** | 4 stades de croissance (*Œuf écaillé → Bébé Dragonnet → Jeune Dragonnet → Dragon Adulte*) avec **3 lignées adultes** selon la qualité moyenne des soins | `src/tamagucci.c`, `src/renderer3d.c` | ✅ |
| **Sauvegarde structurée + historique** | Fichier clé-valeur `save/tamagucci.sav` (`[TAMAGUCCI_STATE_V1]` + `[HISTORY]` horodaté sur 48 entrées), écrit de manière atomique via fichier `.tmp` puis `rename()` | `src/save.c` | ✅ |
| **Interface Web dédiée (HTML/CSS)** | Interface Atelier responsive servie directement par le binaire C, jauges animées en transitions CSS fluides (`cubic-bezier`), thème dynamique Jour/Nuit et mise à l'échelle par *container queries* CSS | `src/ascii_world.c`, `web/style.css` | ✅ |
| **Sans JS complexe** | Aucun moteur ni logique métier côté navigateur : un simple pont minimal (~120 lignes) écoute `EventSource("/api/stream")` et envoie les clics via `fetch("/api/action")` | `web/app.js` | ✅ |
| **Affichage compagnon, jauges & humeur** | Rendu temps réel du dragonnet SQL, de ses 4 jauges colorées (avec pulsation CSS d'alerte sous `25 %`), de sa pastille d'humeur (11 états) et de sa pensée courante | `src/ascii_world.c`, `src/server.c` | ✅ |
| **Dimension collaborative** | Le serveur HTTP `poll()` accepte jusqu'à **8 clients SSE simultanés** : plusieurs onglets ou membres connectés voient SQL bouger et réagir aux soins en temps réel partagé | `src/server.c` | ✅ |

### Fonctionnalités bonus développées au-delà de l'énoncé

- **Moteur de rendu 3D micro-ASCII temps réel (`216×76`) en C pur** : caméra perspective, Z-buffer flottant, éclairage directionnel + lumières ponctuelles (braséro, lanterne, aura de SQL), ombres portées analytiques et grain organique multi-glyphes.
- **Miroir d'eau & reflets liquides en direct** : la rivière au premier plan reflète dynamiquement les arbres, SQL, ses accessoires et la lune cratérisée voilée de nuages dérivants.
- **Sommeil adaptatif sur place (`z → Z → Z`)** : SQL s'endort exactement là où il se trouve avec **3 vraies postures 3D distinctes** selon son âge (*boule cocon Bébé*, *profil allongé Jeune*, *grand anneau sous doubles ailes en cape Adulte*), respiration lente, volutes de fumée aux narines et chaîne diagonale lumineuse `z → Z → Z`.
- **Dressing Gucci 3D progressif (`★`)** : 5 accessoires sculptés en 3D (*Écharpe GG*, *Lunettes Or*, *Bob Monogramme*, *Chaîne Dorée*, *Couronne Royale*) adaptés aux postures éveillées comme endormies et visibles dans le reflet de l'eau.
- **Système de cooldowns anti-spam & garde-fous intelligents** : barres de recharge dorées temps réel sur chaque soin, blocage automatique quand une jauge est pleine (*Repu*, *Sain*) et synchronisation avec la vitesse du jeu (`×5`, `+2h`).
- **Cycle Jour/Nuit complet & Météo dynamique** : *Aube, Jour, Crépuscule, Nuit* (automatique en 2 min ou sélection directe en 1 clic) et 4 ambiances météo (*Ciel clair, Brise d'automne, Pluie fine, Nuit aux lucioles*).

---

## 2. Galerie visuelle

| Nuit lunaire & Bébé endormi (`z → Z → Z`) | Cooldowns temps réel & Mode Jour |
| :---: | :---: |
| ![Bébé Dragonnet endormi sous la lune](docs/preview-night-baby-sleep.png) | ![Cooldowns actifs avec barres dorées](docs/preview-day-cooldowns.png) |
| *Bébé Dragonnet lové en boule cocon sur place, chaîne `z → Z → Z` et reflet de la lune cratérisée.* | *Compteurs (`3s / 9s / 22s / 10s`) et barres de recharge dorées pilotés en direct par SSE.* |

| Sommeil Adulte sous doubles ailes | Dressing Gucci & Progression par étoiles (`★`) |
| :---: | :---: |
| ![Dragon Adulte endormi avec Couronne Royale](docs/preview-night-adult-sleep.png) | ![Dressing Gucci et seuils d'étoiles](docs/preview-dressing-gucci.png) |
| *Posture Adulte en grand anneau, doubles ailes repliées en cape et Couronne Royale.* | *Écharpe GG équipée et seuils dorés (`30 ★` à `120 ★`) affichés sur les pièces verrouillées.* |

> 📄 Une fiche synthétique imprimable de 3 pages est également disponible à la racine du dépôt : **[Tamagucci_Presentation.pdf](Tamagucci_Presentation.pdf)**.

---

## 3. Architecture globale & Organisation des fichiers

### Flux de données de bout en bout

```mermaid
flowchart LR
    CLI["main.c — CLI & Init"] --> SIM["tamagucci.c — Cycle de vie, IA 3D & Cooldowns"]
    SIM <--> SAVE["save.c — Sauvegarde atomique save/tamagucci.sav"]
    SIM --> R3D["renderer3d.c — Pipeline 3D ASCII 216x76 & RLE"]
    R3D --> SRV["server.c — Serveur HTTP POSIX poll()"]
    SIM --> HTML["ascii_world.c — Page HTML initiale"]
    HTML --> SRV
    SRV -- "SSE /api/stream (~18 FPS + JSON 4 Hz)" --> WEB["Navigateur — style.css + app.js"]
    WEB -- "POST /api/action (soins, cycle, style)" --> SRV
    SRV --> SIM
```

### Arborescence et rôle de chaque fichier

```text
.
├── Makefile                     # Règles de compilation C11 stricte (-Wall -Wextra -Werror -O2 -lm)
├── build.bat                    # Compilation Windows sans make (gcc MinGW-w64)
├── Tamagucci_Presentation.pdf   # Fiche de présentation illustrée (3 pages A4)
├── src/
│   ├── platform.h               # Portabilité POSIX / Windows (sockets, horloge, fichiers)
│   ├── main.c                   # Point d'entrée, parsing CLI (--port, --name, --continue, --help)
│   ├── tamagucci.h / .c         # Moteur métier : jauges, IA 3D, évolutions, sommeil, cooldowns, météo
│   ├── renderer3d.h / .c        # Moteur 3D micro-ASCII 216×76 (Z-buffer, ombres, herbe, dragon, reflets)
│   ├── ascii_world.h / .c       # Constructeur HTML dynamique embarquant la 1re frame 3D au chargement
│   ├── server.h / .c            # Serveur HTTP POSIX non-bloquant (poll) + diffuseur SSE multi-clients
│   └── save.h / .c              # Lecture/écriture atomique (.tmp -> rename) de l'état et du journal
├── web/
│   ├── style.css                # Design Atelier, thèmes Jour/Nuit, transitions de jauges & container queries
│   └── app.js                   # Pont minimal (~120 lignes) reliant le flux SSE et les boutons au serveur C
├── docs/                        # Captures d'écran utilisées dans la documentation
└── save/
    └── tamagucci.sav            # Sauvegarde générée et mise à jour automatiquement à l'exécution
```

---

## 4. Fonctionnement de la simulation de A à Z

### 4.1 Rythme temporel & Modes de vitesse

- En vitesse normale (`×1`), **1 seconde réelle correspond à `0,20` heure dans le sanctuaire**, soit **un cycle complet de 24 heures toutes les 2 minutes**.
- Le bouton **`×5`** multiplie par 5 l'écoulement du temps (cycle de 24 h en 24 secondes, idéal pour observer rapidement le cycle solaire/lunaire et accélérer les cooldowns).
- Le bouton **`+2h`** fait avancer instantanément la simulation de 2 heures en 8 sous-pas physiques et **réinitialise tous les cooldowns de soin**.

### 4.2 Les 4 jauges vitales, l'humeur et la santé

Chaque tick du moteur (`tamagucci_tick`) met à jour les 4 jauges bornées entre `0 %` et `100 %` (`dh` = heures écoulées dans le monde) :

| État de SQL | Faim | Énergie | Bonheur | Santé |
| :--- | :--- | :--- | :--- | :--- |
| **Éveillé** | `-1,55 / h` | `-1,25 / h` | `-1,05 / h` *(pluie `-0,6`, lucioles `+0,45`, faim `< 20 %` `-1,4`)* | `+1,1 / h` si jauges hautes (`faim > 50`, `énergie > 40`, `bonheur > 40`) |
| **Endormi** | `-0,65 / h` | **`+6,50 / h`** | Stable | **`+3,2 / h`** si `faim > 20 %` et non malade |
| **Négligé / Malade** | Continue | Continue | `-0,9 / h` si malade | `-1,6 / h` si `faim < 14 %` ou `énergie < 10 %` ; **`-1,9 / h`** si malade |

- **Maladie** : lorsque SQL est négligé et que sa *Santé* passe sous `45 %`, il peut tomber **Malade** (ses écailles prennent une teinte pâle violacée et sa santé décline jusqu'à ce qu'on utilise *Soigner*).
- **11 états d'humeur dynamiques** : *En incubation, Rayonnant, Paisible, Curieux, En activité, Affamé, Fatigué, Mélancolique, Malade, Endormi, Envolé*.
- **Fin de vie & Renouveau** : si la *Santé* tombe à `0 %`, SQL se dissout en une nuée de braises lumineuses (*Envolé*). Le bouton **Nouvel œuf** permet alors d'accueillir une nouvelle génération (la fenêtre de nom s'affiche de nouveau).

### 4.3 Éclosion automatique & Arbre des évolutions

Dès le lancement d'une nouvelle partie, l'œuf écaillé est déjà posé dans son nid de mousse et **éclot tout seul en ~6 secondes** (`age_hours >= 1.2`) sans aucune action requise. La moyenne glissante de bien-être (`care_accumulator / care_samples`) détermine ensuite sa **lignée adulte** :

```mermaid
flowchart TD
    EGG["Stade 0 : Œuf écaillé (nid de mousse)"] -- "Auto ~6 s (1,2 h) ou 20 ★" --> BABY["Stade 1 : Bébé Dragonnet (+18 ★)"]
    BABY -- "Âge ≥ 10 h et Style ≥ 45 ★" --> YOUNG["Stade 2 : Jeune Dragonnet (+25 ★)"]
    YOUNG -- "Âge ≥ 24 h, Style ≥ 100 ★ & Soin moyen ≥ 76 %" --> GOLD["Stade 3A : Dragon Impérial Doré"]
    YOUNG -- "Âge ≥ 24 h, Style ≥ 100 ★ & Soin moyen 50..75 %" --> WILD["Stade 3B : Dragon Émeraude Sauvage"]
    YOUNG -- "Âge ≥ 24 h, Style ≥ 100 ★ & Soin moyen < 50 %" --> MIST["Stade 3C : Dragon des Brumes"]
```

### 4.4 Actions de soin, Cooldowns & Garde-fous anti-spam

Pour éviter le spam abusif tout en gardant un gameplay fluide, le moteur C applique des **cooldowns** (accélérés en `×5`, remis à zéro par `+2h`) ainsi que des **verrous sur jauges pleines** :

| Action | Effets sur SQL | Style gagné | Cooldown (`×1`) | Condition / Garde-fou |
| :--- | :--- | :---: | :---: | :--- |
| **Nourrir** | `+26` Faim, `+8` Bonheur, `+4` Santé, réveille SQL et souffle des étincelles | `+8 ★` | **`12 s`** | Bloqué avec badge **« Repu »** si `Faim ≥ 99,5 %` |
| **Jouer** | `+22` Bonheur, `-11` Énergie, `-6` Faim, saut acrobatique 3D pendant `4 s` + gerbe de braises | `+14 ★` | **`15 s`** | Bloqué avec badge **« Épuisé »** si `Énergie < 12 %` |
| **Dormir / Réveiller** | Endort ou réveille immédiatement SQL à l'endroit exact où il se trouve | — | **Aucun** | Désactivé uniquement tant que SQL est encore un œuf |
| **Soigner** | Guérit la maladie, `+30` Santé, `+6` Énergie | `+6 ★` | **`25 s`** | Actif uniquement si **malade** ou `Santé < 85 %` (sinon badge **« Sain »**) |
| **Caresser** (suivi du nom) | `+14` Bonheur, `+3` Santé (ronronne sans se réveiller s'il dort déjà) | `+10 ★` | **`10 s`** | Toujours disponible tant que SQL est en vie |

### 4.5 Sommeil adaptatif sur place

- **Zéro déplacement parasite** : au clic sur *Dormir* — ou automatiquement si son *Énergie* descend sous **`15 %`** — SQL s'arrête net là où il se trouve (`target_x = pos_x`, `target_y = pos_y`, `moving = false`) et aplatit un nid dans l'herbe autour de lui.
- **Réveil intelligent** : il se réveille tout seul une fois remonté à `100 %` d'énergie (avec un verrou anti-réveil immédiat si vous lancez volontairement une sieste alors qu'il est déjà presque reposé).
- **3 morphologies 3D de sommeil** :
  1. **Bébé Dragonnet** : toute petite boule cocon compacte, pattes rentrées sous le menton, aile repliée et pointe de queue incandescente près du museau.
  2. **Jeune Dragonnet** : lové de profil dans l'herbe, pattes avant étendues sous la mâchoire, aile repliée le long du flanc et queue sinueuse en S.
  3. **Dragon Adulte** : grand anneau majestueux au sol, **doubles ailes repliées en cape** (haute crête dorsale + aile drapée sur les côtes), longues cornes et queue enveloppante.
- **Signes visuels** : respiration lente, fines volutes de fumée aux narines et chaîne diagonale **`z → Z → Z (3×3)`** entourée d'un léger halo de contraste pour rester lisible de jour comme de nuit.

### 4.6 Dressing Gucci 3D (`★`)

Les points de style (`★`) gagnés en prenant soin de SQL débloquent 5 accessoires haute couture modélisés en volumes 3D (visibles éveillé, endormi et dans le reflet de la rivière) :

| Accessoire | Coût requis | Déblocage alternatif | Détail visuel 3D |
| :--- | :---: | :---: | :--- |
| **Naturel** | `0 ★` | Dès le départ | Écailles naturelles de la lignée de SQL |
| **Écharpe GG** | `15 ★` | Stade *Bébé* | Col tricoté vert/rouge/or + ruban flottant monogrammé `G` |
| **Lunettes Or** | `30 ★` | — | Monture dorée oversize, verres sombres et reflets blancs `/` |
| **Bob Monogramme** | `55 ★` | Stade *Jeune* | Couronne crème-or, bande vert-rouge Gucci, large bord et double `GG` |
| **Chaîne Dorée** | `85 ★` | — | Maillons cubains dorés sur le poitrail + médaillon lumineux `GG` |
| **Couronne Royale** | `120 ★` | Stade *Adulte* | Couronne circulaire 3D sertie d'émeraudes et rubis + étoiles en orbite |

### 4.7 Cycle Jour/Nuit & Météo du sanctuaire

- **4 phases lumineuses** : **Aube** (`05h30–08h30`), **Jour** (`08h30–17h30`), **Crépuscule** (`17h30–20h30`) et **Nuit** (`20h30–05h30`), contrôlant la course du soleil ou de la lune, la direction des ombres portées et l'intensité des feux.
- **4 météos** : *Ciel clair*, *Brise d'automne* (feuilles portées par le vent et ondulation accrue des herbes), *Pluie fine* (averses obliques et ronds d'eau sur le bassin) et *Nuit aux lucioles* (essaim lumineux en 3D).

---

## 5. Sous le capot : Moteur 3D, Serveur HTTP/SSE & Sauvegarde

### 5.1 Pipeline 3D micro-ASCII `216×76` en 4 passes (`src/renderer3d.c`)

Chaque image de `216 × 76` cellules (`16 416` caractères) est calculée en ~2 ms par le CPU en 4 passes successives :

1. **Passe 1 — Ciel, Astres & Relief par lancer de rayons** : projection analytique du soleil ou de la lune cratérisée, étoiles scintillantes, nuages en bruit fractal (`fbm2f`), montagnes lointaines, lancer de rayon sur la hauteur du terrain `terrain_height(x, z)`, dalles de pierre et berge sculptée avec calcul des ombres portées (`compute_ground_shadow`).
2. **Passe 2 — Végétation volumétrique, Sanctuaire & SQL articulé** : portique Torii, arbres à dômes foliaires volumétriques (`draw_foliage_dome_3d`), braséro à flammes dynamiques, **~2 960 brins d'herbe individuels** (`40×74`) qui ondulent doucement et s'écartent sous les pattes de SQL, puis rastérisation Z-buffer d'ellipsoïdes ombrés pour SQL (jambes à 3 segments `hanche → genou → patte`, ailes articulées à 3 nervures, cornes, mâchoire, accessoires Gucci) et détourage par halo sombre (`g_dragon_mask`).
3. **Passe 3 — Bassin miroir & Reflets déformés en direct** : copie instantanée de la scène aérienne (`g_above`), puis projection du plan d'eau `y = 0` avec distorsion sinusoïdale calme, mélange de Fresnel et reflet haute définition de la lune cratérisée traversée par un voile de nuages sombres.
4. **Passe 4 — Particules 3D & Sérialisation RLE `#rgb`** : braises montantes, lucioles, pétales et pluie, puis encodage par plages de couleurs voisines (`<b style=color:#rgb>...</b>`) afin de diviser la bande passante HTML par ~6.

### 5.2 Serveur HTTP POSIX & Streaming SSE (`src/server.c`)

Le binaire intègre son propre serveur HTTP/1.1 non-bloquant construit autour d'une boucle unique `poll()` :

| Méthode & Route | Type de réponse | Rôle |
| :--- | :--- | :--- |
| `GET /` | `text/html` | Sert l'interface complète générée par `ascii_world.c` avec la frame 0 déjà présente |
| `GET /style.css`, `GET /app.js` | `text/css`, `application/javascript` | Sert la feuille de style et le pont minimal d'écoute SSE |
| `GET /api/stream` | `text/event-stream` | Flux **Server-Sent Events** temps réel : événements `f` (frame 3D toutes les `55 ms`, ~18 FPS) et `s` (état JSON complet toutes les `250 ms`) |
| `GET /api/state` | `application/json` | Retourne l'état courant de SQL, ses jauges, cooldowns et historique |
| `POST /api/action` | `application/json` | Exécute une action (`action=name:<nom>`, `feed`, `play`, `sleep`, `heal`, `pet`, `equip_0..5`, `phase_day`, `speed_5`, `advance`, `weather`, `save`, `reset`). Tant que l'œuf n'a pas de nom, seule `name:<nom>` est acceptée et diffuse aussitôt le nouvel état à tous les clients connectés |

### 5.3 Format de la sauvegarde structurée atomique (`save/tamagucci.sav`)

Pour garantir qu'aucune coupure (fermeture brutale, `Ctrl+C`) ne corrompe la sauvegarde, `tamagucci_save_write` écrit d'abord dans `save/tamagucci.sav.tmp`, vérifie `fflush()`, puis effectue un remplacement atomique `rename()` vers `save/tamagucci.sav`.

```ini
[TAMAGUCCI_STATE_V1]
name=SQL
named=1
stage=3
variant=1
alive=1
sick=0
sleeping=0
age_hours=28.450
care_accumulator=4120.500
care_samples=50
style_points=145
hunger=84.00
energy=91.50
happiness=92.00
health=100.00
pos_x=48.20
pos_y=56.10
facing=1
world_hour=21.400
world_day=3
weather=3
time_scale=1
accessories_unlocked=63
accessory_equipped=5
thought=SQL porte fièrement : Couronne Royale.
emote=✦
last_saved=1795172400

[HISTORY]
20/11 15:32:16|CARESSER|Gratouilles sous les écailles (+14 bonheur, +10 style).
20/11 15:32:10|JOUER|Partie de voltige dans la clairière (+22 bonheur, +14 style).
20/11 15:32:07|NOURRIR|Baies chaudes offertes (+26 faim, +8 bonheur).
```

---

## 6. Installation, Compilation & Lancement (macOS, Linux & Windows)

### Sur macOS & Linux (natif)

Aucun paquet externe n'est requis (uniquement `cc` / `clang` ou `gcc`, et `make`). Sur macOS, installez-les une fois avec `xcode-select --install` :

```bash
make clean && make
./tamagucci --port 8080
```

Ouvrez ensuite **http://localhost:8080** dans votre navigateur.

---

### Sur Windows — Méthode 1 (Recommandée) : natif avec MSYS2 UCRT64

Le jeu compile en `.exe` Windows natif grâce à `src/platform.h` (Winsock à la place des sockets POSIX). Le jeu reste identique.

1. Installez **MSYS2** depuis https://www.msys2.org/ puis ouvrez le terminal **« MSYS2 UCRT64 »**.
2. Installez `gcc` et `make` (une seule fois) :
   ```bash
   pacman -S --needed mingw-w64-ucrt-x86_64-gcc make
   ```
3. Compilez et lancez :
   ```bash
   cd "/c/Users/<VotreNom>/Tamagucci"
   make clean && make
   ./tamagucci.exe --port 8080
   ```
4. Ouvrez **http://localhost:8080** dans votre navigateur.

Sans `make`, depuis **cmd** ou **PowerShell**, avec un `gcc` MinGW-w64 dans le `PATH` (MSYS2 UCRT64 via `C:\msys64\ucrt64\bin`, w64devkit ou WinLibs) :

```bat
cd "C:\Users\<VotreNom>\Tamagucci"
:: compile tamagucci.exe
build.bat
:: ou : compile, lance le serveur et ouvre le navigateur
build.bat run
:: lancer sans recompiler
tamagucci.exe --port 8080
```

Dans PowerShell, préfixez par `.\` : `.\build.bat run`, `.\tamagucci.exe --port 8080`.

Lancez toujours `tamagucci.exe` depuis le dossier du projet : il lit `web/` et `save/` en chemins relatifs.

> Visual Studio / MSVC n'est pas pris en charge : utilisez gcc (MinGW-w64).

---

### Sur Windows — Méthode 2 : WSL 2 (Ubuntu)

1. Ouvrez **PowerShell en administrateur** et installez WSL (une seule fois), puis redémarrez si demandé :
   ```powershell
   wsl --install
   ```
2. Dans le terminal **Ubuntu**, installez les outils de compilation C :
   ```bash
   sudo apt update && sudo apt install -y build-essential
   ```
3. Compilez et lancez :
   ```bash
   cd "/mnt/c/Users/<VotreNom>/Tamagucci"
   make clean && make
   ./tamagucci --port 8080
   ```
4. Ouvrez **http://localhost:8080** dans votre navigateur Windows.

---

## 7. Options CLI & Dépannage

### Options de ligne de commande

| Commande | Description |
| :--- | :--- |
| `./tamagucci` | Lance le serveur sur le port par défaut (`8080`) avec une nouvelle partie : l'œuf n'a pas encore éclos |
| `./tamagucci --continue` | Reprend la partie sauvegardée dans `save/tamagucci.sav` (nouvelle partie si le fichier n'existe pas) |
| `./tamagucci --port 8089` | Choisit un port HTTP personnalisé (`1024..65535`) |
| `./tamagucci --name Ignis` | Nom affiché en exemple dans la fenêtre de nom (défaut : `SQL`) |
| `./tamagucci --reset` | Ancienne option, toujours acceptée : même effet que le lancement par défaut |
| `./tamagucci --help` | Affiche l'aide rapide des options en console |
| `Ctrl + C` | Intercepte `SIGINT`/`SIGTERM`, sauvegarde proprement `save/tamagucci.sav` et ferme le serveur |

### Dépannage rapide

- **`bind: Address already in use`** : une instance de `./tamagucci` tourne déjà sur ce port. Lancez sur un autre port (`./tamagucci --port 8089`) ou arrêtez l'instance précédente (`pkill -x tamagucci`, ou `taskkill /IM tamagucci.exe` sous Windows).
- **Erreur de format d'exécutable après copie Mac ↔ Windows/Linux** : exécutez toujours `make clean && make` (ou `build.bat` sous Windows) pour supprimer les fichiers objets `.o` compilés sur l'autre système d'exploitation.
- **L'œuf n'éclot pas et l'horloge ne bouge pas** : le jeu attend le nom du Tamagucci. Validez la fenêtre de nom ; si elle n'apparaît pas, rechargez la page (F5).
- **Un bouton de soin est grisé sans compte à rebours** : vérifiez l'étiquette à droite du bouton — **« Repu »** signifie que la *Faim* est déjà à `100 %`, **« Sain »** que SQL n'est pas malade et a au moins `85 %` de *Santé*, et **« Épuisé »** qu'il a moins de `12 %` d'*Énergie* (faites-le dormir d'abord).

---

## 8. Équipe & Cadre du projet

- **Projet** : *Tamagucci — Moteur de Tamagotchi / Compagnon Virtuel en C*
- **Compagnon** : **SQL** (Dragonnet évolutif du Sanctuaire)
- **Groupe de travail** : ROBERT Erwan, MAILLOT Maenice, ALI Yanisse, VIRAPIN Dhiessene
- **Technologies** : C11 standard, sockets POSIX (Winsock sous Windows), HTML5, CSS3, Server-Sent Events (SSE)
