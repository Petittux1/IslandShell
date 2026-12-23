<div align="center">

# IslandShell

**Un environnement de bureau Windows 11 (x64) inspiré de macOS, natif en C++23, ultra-léger et tout en verre liquide sombre.**
<sub>*Anciennement Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=Release)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=T%C3%A9l%C3%A9chargements)](https://github.com/Petittux1/IslandShell/releases)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![Idle CPU](https://img.shields.io/badge/Idle%20CPU-0.000%25-30D158?style=flat-square)](#benchmarks-vs-windows-11-stock)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

[English](README.md) · [简体中文](README.zh-CN.md) · **Français**

<br>

<img src="docs/screenshots/desktop_overview.jpg" alt="Bureau IslandShell avec Dynamic Island, MacFinder, MacActivityMonitor et le Dock macOS" width="100%">

<br>

<table>
  <tr>
    <td align="center" width="58%">
      <img src="docs/screenshots/island_weather.jpg" alt="Panneau météo de la Dynamic Island" width="100%">
      <br><sub><b>Dynamic Island — Météo et statistiques en direct</b></sub>
    </td>
    <td align="center" width="42%">
      <img src="docs/screenshots/island_tray.png" alt="Zone de notification de la Dynamic Island" width="100%">
      <br><sub><b>Barre de notification — Glisser-déposer et épingler</b></sub>
    </td>
  </tr>
</table>

</div>

---

## Présentation

Utilisable aux côtés de Windows (`--hide-taskbar`) ou en remplacement complet d'`explorer.exe` comme `Winlogon\Shell` (`--shell`), **sans Windhawk à l'exécution**. Vous profitez d'une interface **Liquid Glass** sombre unifiée, d'un Finder personnalisé, d'un Moniteur d'activité, d'animations GPU fluides et d'une recherche instantanée sur tout le PC, le tout en consommant **~3× moins de RAM et de handles** que le shell Windows 11 d'origine.

> **Langue unifiée en direct :** Changer la langue dans les **paramètres de l'Island** met instantanément à jour l'Island, le Dock, le Bureau, le Launcher, `MacFinder`, `MacActivityMonitor`, l'OSD volume et `Win+R` (**Français**, **English**, **简体中文**).

**Pour qui ?** Pour tous ceux qui cherchent une suite de personnalisation Windows 11 open source et un remplacement d'`explorer.exe` en **C++23 / Win32 / Direct2D** natif — sans lourdeur Electron/WebView2, sans Windhawk en tâche de fond et réversible vers Windows stock à tout moment.

---

## Points forts

- **🏝️ Dynamic Island & Launcher**
  Contrôles média, météo, notifications, zone de notification réorganisable, Centre de contrôle avec **luminosité multi-écrans** (écran interne + écrans externes DDC/CI), recherche de fichiers sur tout le PC et **recherche des paramètres Windows** avec favoris.

- **🚀 Dock macOS autonome**
  Dock flottant Liquid Glass avec **icônes Squircle macOS** optionnelles (`SHIL_JUMBO` 256×256), icônes auto-réparatrices pour les apps UWP / à mise à jour automatique, **taille d'icônes indépendante par écran** (résolutions mixtes) et **raccourcis système librement réorganisables** (Finder, Moniteur d'activité, Corbeille) activables dans les paramètres de l'Island.

- **✨ Animations de fenêtres GPU *(optionnel, désactivé par défaut)***
  18 effets Direct3D 11 + DirectComposition avec **curseurs de durée indépendants (`100–800 ms`)** pour l'ouverture, la réduction/restauration et la fermeture :
  - **Ouverture (6) :** Pop depuis le Dock, Génie depuis le Dock, Ressort, Glissé 3D (KDE), Volet 3D (macOS), Onde liquide
  - **Réduction / Restauration (5) :** Ressort, Ressort Dock, Génie macOS (48 bandes), Glissé 3D (KDE), Pliage Origami
  - **Fermeture (7) :** Désintégration, Poussière, Éclats de verre, TV rétro, Ressort & Fondu, Flammes, Glissé 3D (KDE)
  - **Bascule Alt+Tab :** légère inclinaison 3D
  - Repose sur `MacAnimHook.dll` (15 Ko, signé, **totalement déchargé** lorsque l'option est désactivée, `0.000%` CPU au repos) et un cache persistant de shaders DXBC (`anim_shaders.bin`).

- **📁 MacFinder (`MacFinder.exe`)**
  Gestionnaire de fichiers natif Direct2D Liquid Glass : **double panneau (`F3`)**, onglets, fil d'Ariane et barre de commandes (`wt`, `cmd`, `code .`, `%appdata%`), **détection automatique des clouds navigables** (OneDrive, Google Drive, WPS Cloud), **index USN `v2` mappé en mémoire et partagé**, cache de miniatures persistant + aperçu rapide EXIF/RAW, zoom 6 niveaux via `Ctrl+Molette` (liste et grille indépendantes), volet d'aperçu (`Espace`), navigation/extraction ZIP/7-Zip/RAR et sous-menu unique `Compresser ▸`, association persistante *« Ouvrir avec → Toujours utiliser »*, surlignage automatique depuis le navigateur et menus contextuels Liquid Glass (Coller le raccourci, analyse Defender, Xiaomi Share, Définir en fond d'écran).

- **📊 MacActivityMonitor (`MacActivityMonitor.exe`)**
  Gestionnaire des tâches natif Direct2D : tableau de processus virtualisé, graphiques en direct 60 s CPU (global + par cœur), mémoire, multi-GPU (DXGI + PDH), disque et réseau, gestion du démarrage en 1 clic et raccourci de secours vers `Taskmgr.exe`.

- **🎛️ Interface audio matérielle & OSD volume Liquid Glass**
  Molette de volume clavier et touches média natives en mode `--shell` avec un HUD Liquid Glass animé en courbe non linéaire. Contrôle optionnel direct du fader DSP de votre carte son USB (ex. **LEWITT CONNECT 6** — Enceintes / Casque 1 / Casque 2 / Loopback 1) avec affichage **dB + %** dans l'OSD et le Centre de contrôle.

- **🖥️ Bureau, Alt+Tab & Spotlight `Win+R`**
  Placement libre des icônes façon macOS + réorganisation/alignement, glisser-déposer OLE, synchronisation automatique du fond d'écran Windows sur plusieurs résolutions, sélecteur `Alt+Tab` Acrylique et boîte `Win+R` style Spotlight.

---

## Benchmarks vs. Windows 11 stock

Mesurés en direct sous **Windows 11 x64 (24 processeurs logiques)** en mode `--shell` :

| Indicateur | Ce projet | Hôtes Win11 restants / stock\* | Résultat |
|---|---:|---:|---|
| **Working Set (RAM)** (`MacIslandDock` + superviseur) | **204.8 Mo** | 536.5 Mo *(+ `explorer.exe`)* | **2,6× plus léger** *(~3–4× vs. stock complet)* |
| **Mémoire privée (Commit)** (`MacIslandDock` + superviseur) | **215.0 Mo** | 359.3 Mo *(+ `explorer.exe`)* | **-40 % vs. hôtes restants** *(~3× vs. stock)* |
| **CPU au repos** | **0.000 %** | 0.000–0.013 % | **Aucune charge au repos** |
| **Threads / Handles noyau** | **72 / 1 520** | 119 / 4 845 *(+ `explorer.exe`)* | **3,2× moins de handles** |
| **Index PC complet** (`1 200 316` fichiers, `v2` mmap) | **75.68 Mo** disque · **0.19 ms** · **+0.15 Mo** privé | Service `SearchIndexer` | **Partagé Dock & Finder, 15–51 ms** |
| **MacFinder** (`Downloads`, 227 éléments) | **24.8 Mio** WS privé · **0.0 % CPU** | 133.6 Mio (`explorer.exe`) | **5,4× plus léger** |
| **MacActivityMonitor** (graphiques live) | **30.7 Mio** WS privé · **~0.3 % CPU** | 79.9 Mio · 6.1 % CPU (`Taskmgr.exe`) | **-61,5 % RAM, ~20× moins de CPU** |

<sub>\*Hôtes Win11 encore présents en mode `--shell` (`SearchHost`, `StartMenuExperienceHost`, `ShellHost`×2, `TextInputHost`). Windows 11 stock ajoute aussi `explorer.exe` (~150–300 Mo, ~2 000–3 000 handles) et `Widgets`/WebView2 (~100–300 Mo).</sub>

---

## Démarrage rapide

### 1. Télécharger et extraire
Récupérez la dernière archive `IslandShell-v*-win64.zip` sur [**Releases**](https://github.com/Petittux1/IslandShell/releases) et extrayez-la dans un dossier fixe (ex. `C:\Tools\IslandShell\`). Contenu inclus :
- `MacIslandDock.exe`, `MacIslandDock_uiaccess.exe`, `MacIslandLauncher.exe`, `MacAnimHook.dll`
- `MacFinder.exe`, `MacActivityMonitor.exe`
- `scripts\` (`install_uiaccess.ps1`, `toggle_shell.ps1`, `reload_shell.ps1`, `toggle_default_finder.ps1`, `debloat.ps1`)

### 2. Essayer sans risque en mode App (conserve `explorer.exe`)
```powershell
.\MacIslandDock.exe --hide-taskbar
```
Ou activer le démarrage automatique aux côtés de Windows :
```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app
```

### 3. Passer en mode Shell complet (remplace `explorer.exe`)
**Recommandé (UIAccess — certificat local signé, active les animations de fenêtres et l'interaction avec les fenêtres élevées) :**
```powershell
# 1. Dans un PowerShell Administrateur
.\scripts\install_uiaccess.ps1 -SkipBuild

# 2. Dans un PowerShell normal (non élevé)
Start-Process "C:\Program Files\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'
```
*(Ou sans UIAccess : `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell`, puis déconnexion/reconnexion.)*

### 4. Optionnel : Debloat réversible & Finder par défaut
```powershell
# Aperçu des changements (lecture seule, sans droits admin)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Appliquer / Annuler (PowerShell Administrateur ; sauvegarde JSON complète automatique)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo

# Définir ou retirer MacFinder comme gestionnaire de dossiers par défaut (utilisateur courant)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1
```

### 5. Revenir à Windows stock / Récupération d'urgence
- **Retour normal :** `powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock`, puis déconnexion et reconnexion.
- **Urgence :** Appuyez sur **`Ctrl + Maj + Échap`** → **Fichier → Exécuter une nouvelle tâche** → tapez **`explorer.exe`**. Un superviseur automatique relance aussi `explorer.exe` après 5 plantages en 60 secondes (`%LOCALAPPDATA%\MacIslandDock\crash.log`).

---

<details>
<summary><b>⌨️ Raccourcis clavier</b></summary>

<br>

#### Shell global (mode `--shell`)
| Raccourci | Action |
|---|---|
| `Win` | Ouvrir le Launcher de la Dynamic Island |
| `Win + E` | Ouvrir **MacFinder** |
| `Win + R` | Ouvrir la fenêtre Exécuter style Spotlight |
| `Win + D` | Afficher / masquer le bureau |
| `Win + I` | Ouvrir les paramètres Windows |
| `Win + Maj + S` | Outil Capture d'écran |
| `Win + Espace` | Changer de langue de saisie |
| `Ctrl + Maj + Échap` | Ouvrir **MacActivityMonitor** |
| `Alt + Tab` / `Alt + Maj + Tab` | Sélecteur d'applications Liquid Glass (`Échap` annule) |

#### MacFinder (`MacFinder.exe`)
| Raccourci | Action |
|---|---|
| `Ctrl + Molette` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | Zoom 6 niveaux (liste ou grille indépendante) |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | Nouvel onglet / Fermer / Changer d'onglet |
| `Ctrl + L` ou `Alt + D` | Modifier le chemin ou lancer une commande (`wt`, `cmd`, `powershell`, `code .`, `%appdata%`) |
| `Ctrl + F` / `Ctrl + Maj + F` | Recherche rapide / Index USN PC complet (`pc:` ou `*`) |
| `F3` / `Tab` | Activer le double panneau / Changer de panneau |
| `Ctrl + H` / `Espace` | Fichiers cachés / Volet d'aperçu rapide |
| `F2` / `Suppr` / `Maj + Suppr` / `Ctrl + Maj + N` | Renommer (lot sur multi-sélection) / Corbeille / Suppression définitive / Nouveau dossier |
| `Ctrl + Z` / `Ctrl + Y` | Annuler / Rétablir les opérations |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | Copier / Couper / Coller fichiers, capture PNG ou texte / Tout sélectionner |
| `Alt + Gauche` / `Alt + Droite` / `Retour arrière` | Précédent / Suivant / Dossier parent |

</details>

<details>
<summary><b>🛠️ Compiler depuis les sources</b></summary>

<br>

#### Prérequis
1. **Windows 11 (x64)**
2. **Clang 20+ (`x86_64-w64-mingw32`)** — utilise par défaut `C:\Program Files\Windhawk\Compiler\bin\clang++.exe` (modifiable via `-ClangPath` ou `$env:CLANG_PATH`).
3. **Python 3.10+** — applique les patchs sur le cœur amont et intègre `src/app.manifest`.
4. **`mac-island-dock.wh.cpp` amont (v3.4.1)** *(uniquement requis pour `-Target shell` ou `all`)* — installable via [Windhawk](https://windhawk.net) ou depuis `upstream-mac-island-dock-v3.4.1-source.zip` sur Releases (`$env:MAC_ISLAND_SRC`). `MacFinder` et `MacActivityMonitor` se compilent sans aucun fichier externe.

```powershell
# Tout compiler (shell, launcher, MacAnimHook.dll, finder, monitor)
.\build.ps1 -Target all

# Compiler le shell UIAccess + launcher + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# Compiler uniquement MacFinder ou MacActivityMonitor
.\build.ps1 -Target finder
.\build.ps1 -Target monitor

# Installer la version UIAccess signée dans C:\Program Files\MacIslandDock\
.\scripts\install_uiaccess.ps1 -SkipBuild

# Remplacement à chaud des binaires *_new.exe (mode sans UIAccess)
.\scripts\reload_shell.ps1
```

</details>

<details>
<summary><b>🧩 Crédits et licence</b></summary>

<br>

| Composant | Origine | Auteur / Source | Notes |
|---|---|---|---|
| **Cœur Dynamic Island & Launcher** | Adapté (patch à la compilation) | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali) ([site](https://island.caliberda.com.br), v3.4.1, GPL-3.0) | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) retire les hooks Windhawk/Explorer, limite les animations à 60 FPS, ajoute la recherche PC/Paramètres avec favoris, unifie EN/FR/ZH en direct et intègre les réglages Dock & Animations. |
| **XAML masquage auto de la barre des tâches** | Référence amont | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | Crédité dans `mac-island-dock.wh.cpp`. |
| **Liste debloat & parsing `Win+R`** | Concepts adaptés | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust) (MIT / Apache-2.0) | [`scripts/debloat.ps1`](scripts/debloat.ps1) et `SplitCommandLikeWinRust` dans [`src/run_dialog.cpp`](src/run_dialog.cpp). Aucun code Rust inclus. |
| **Optimisations Finder** | Concepts adaptés | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (MIT) | Cache de miniatures, aperçu EXIF/RAW, WinRT `NeighboringFilesQuery`, index NTFS USN sans élévation, `CopyFile2`/`DeleteFileW` parallèles, association dossier réversible et commandes/coller-en-fichier — codés nativement en C++23. |
| **`MacFinder`, `MacActivityMonitor`, Dock, Shell Host, Icônes du bureau, Moteur d'animations, `MacAnimHook.dll`, Audio DSP, OSD volume, Alt+Tab, Thème Liquid Glass** | **Original** | Ce dépôt | Écrits en C++23 + Win32 / Direct2D / D3D11 / DirectComposition. |

</details>

---

## Licence

Distribué sous licence **GNU General Public License v3.0 (GPL-3.0)** conformément au projet amont *Mac Island & Dock*. Voir [`LICENSE`](LICENSE).
