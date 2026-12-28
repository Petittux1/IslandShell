<div align="center">

# IslandShell

**Un environnement de bureau Windows 11 (x64) inspiré de macOS, natif en C++23, ultra-léger et tout en verre liquide sombre.**
<sub>*Anciennement Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=Release)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=T%C3%A9l%C3%A9chargements)](https://github.com/Petittux1/IslandShell/releases)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![RAM](https://img.shields.io/badge/RAM--59%25_vs_Win11-30D158?style=flat-square)](#benchmarks-vs-windows-11-stock)
[![Dock Idle](https://img.shields.io/badge/Dock_Idle-0.013%25_CPU-30D158?style=flat-square)](#benchmarks-vs-windows-11-stock)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

[English](README.md) · [简体中文](README.zh-CN.md) · **Français**

<br>

<img src="docs/social_preview_fr.png" alt="Bureau IslandShell avec Dynamic Island, MacFinder, MacActivityMonitor et le Dock macOS" width="100%">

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

Utilisable aux côtés de Windows (`--hide-taskbar`) ou en remplacement complet d'`explorer.exe` comme `Winlogon\Shell` (`--shell`), **sans Windhawk à l'exécution**. Vous profitez d'une interface **Liquid Glass** sombre unifiée, d'un Finder personnalisé, d'un Moniteur d'activité, d'animations GPU fluides et d'une recherche instantanée sur tout le PC, le tout en consommant **59 % de RAM privée en moins et 73 % de handles en moins** que le shell Windows 11 d'origine.

> **Langue unifiée en direct :** Changer la langue dans les **paramètres de l'Island** met instantanément à jour l'Island, le Dock, le Bureau, le Launcher, `MacFinder`, `MacActivityMonitor`, `MacTerminal`, l'OSD volume et `Win+R` (**Français**, **English**, **简体中文**).

**Pour qui ?** Pour tous ceux qui cherchent une suite de personnalisation Windows 11 open source et un remplacement d'`explorer.exe` en **C++23 / Win32 / Direct2D** natif — sans lourdeur Electron/WebView2, sans Windhawk en tâche de fond et réversible vers Windows stock à tout moment.

---

## Points forts

- **🏝️ Dynamic Island & Launcher (Cœur `v4.0.0`)**
  Rendu GPU DirectComposition (`WS_EX_NOREDIRECTIONBITMAP`) pour les pilules Island, la bannière et les 56 panneaux jusqu'à **180 Hz** (zéro flash Liquid Glass, instantané ouverture/fermeture). **Fréquence d'animation indépendante par écran** (`Écran / 144 / 120 / 90 / 60 / 30 FPS`), pipeline Direct2D GPU unifié multi-thread, fusion des ticks 1 Hz et sondes système espacées à 5 s, **barre IME chinoise centrée** dans le Launcher, contrôles média, météo, notifications, zone de notification réorganisable, Centre de contrôle avec **luminosité multi-écrans** (écran interne + écrans externes DDC/CI), recherche de fichiers sur tout le PC et **recherche des paramètres Windows** avec favoris.

- **🚀 Dock macOS autonome**
  Dock flottant Liquid Glass avec **pack d'icônes macOS optionnel (modes clair & sombre)** pour le Dock, le Finder et le Bureau (icônes sombres personnalisées & surcharges `%APPDATA%\MacIslandDock\icons\`), **points indicateurs multi-fenêtres** (jusqu'à 4 points : blanc = ouverte, bleu = réduite) et **sélecteur de fenêtres au survol Liquid Glass à coût nul au repos** (`DwmRegisterThumbnail`, badge *Réduit* traduit, restauration/fermeture immédiate). Révélation/survol sans latence, icônes auto-réparatrices (apps UWP / auto-mises à jour), **taille d'icônes indépendante par écran**, raccourcis système librement réorganisables (Finder, Moniteur d'activité, Corbeille) et **icônes Segoe Fluent** dans tous les menus contextuels.

- **✨ Animations de fenêtres GPU *(optionnel, désactivé par défaut)***
  18 effets Direct3D 11 + DirectComposition avec **curseurs de durée indépendants (`100–800 ms`)** pour l'ouverture, la réduction/restauration et la fermeture :
  - **Ouverture (6) :** Pop depuis le Dock, Génie depuis le Dock, Ressort, Glissé 3D (KDE), Volet 3D (macOS), Onde liquide *(lancement sans flash)*
  - **Réduction / Restauration (5) :** Ressort, Ressort Dock, Génie macOS (48 bandes), Glissé 3D (KDE), Pliage Origami
  - **Fermeture (7) :** Désintégration, Poussière, Éclats de verre, TV rétro, Ressort & Fondu, Flammes, Glissé 3D (KDE)
  - **Bascule Alt+Tab :** légère inclinaison 3D
  - Repose sur `MacAnimHook.dll` (15 Ko, signé, **totalement déchargé** lorsque l'option est désactivée) et un cache persistant de shaders DXBC (`anim_shaders.bin`). Son device D3D11 est **isolé de Direct2D et libéré automatiquement après 15 s d'inactivité** (0 thread/VRAM au repos, aucune interférence avec les icônes).

- **📁 MacFinder (`MacFinder.exe`)**
  **Vues 100 % Direct2D virtualisées** avec défilement fluide natif **60–240 Hz** et **clic molette auto-scroll**. **Interface inspirée d'Arke/Arc & page Paramètres intégrée** : **dégradés d'arrière-plan multi-stops façon Zen/Arc**, **couleur d'accentuation personnalisable**, **transparence Acrylique réglable (0–100 %)**, **pack d'icônes macOS optionnel** (dossiers, fichiers, bureau) et **boutons de fenêtre personnalisables** (pastilles Liquid Glass macOS ou glyphes vectoriels Windows sans bordure avec halo radial au survol + ordre entièrement personnalisable). Inclut aussi la **Vue Photos** avec montée en qualité HD progressive, le **volet d'aperçu flottant latéral** (superposition auto en plein écran), **Quick Look (`Espace`)**, **aperçu PDF natif**, recherche récursive dans les sous-dossiers & filtres avancés (`ext:`, `size:`, `date:`, `type:`), index USN `v2` mappé en mémoire et partagé, **tags couleur**, **convertisseur média au clic droit**, **sous-menu `Nouveau ▸`** (dossier, texte, raccourci, etc.), **double panneau (`F3`)**, onglets, barre de commandes (`wt`, `cmd`, `code .`, `%appdata%`), détection automatique des clouds (OneDrive, Google Drive, WPS Cloud), **moteur d'archives ZIP64/7-Zip/RAR** avec sous-menu unique `Compresser ▸`, glisser-déposer OLE et `Ctrl+V` fiables, association persistante *« Ouvrir avec → Toujours utiliser »*, surlignage depuis le navigateur et menus contextuels Liquid Glass avec icônes Fluent.

- **📊 MacActivityMonitor (`MacActivityMonitor.exe`)**
  **Liste de processus 100 % Direct2D virtualisée** avec défilement 60–240 Hz et **clic molette auto-scroll**, graphiques en direct 60 s CPU (global + par cœur), mémoire, multi-GPU (DXGI + PDH), disque et réseau, gestion du démarrage en 1 clic, raccourci de secours vers `Taskmgr.exe`, et **synchronisation en direct des dégradés, de la couleur d'accentuation, de la transparence Acrylique et des boutons de fenêtre** avec MacFinder.

- **⌨️ MacTerminal (`MacTerminal.exe`)**
  Terminal natif ConPTY (PowerShell, PowerShell 7, CMD) avec onglets, volets scindés, fonds Opaque / Acrylique / HyperGlass, menus en anglais, français et chinois.

- **🧩 Également inclus**
  Fond **HyperGlass** (Dock, MacFinder, MacActivityMonitor, MacTerminal ; réglages dans MacFinder, les paramètres Dock de l'Island et le menu engrenage du Terminal), flou de mouvement du curseur **HyperMouse** (optionnel), ancrage **Win+Flèches / Win+M** (`--shell`), **étagère** et **espaces d'onglets** de MacFinder, et **Arrière-plan discret** du Moniteur d'activité (ralentit les apps cochées, uniquement tant que le Moniteur est ouvert).

- **🎛️ Interface audio matérielle & OSD volume Liquid Glass**
  Molette de volume clavier et touches média natives en mode `--shell` avec un HUD Liquid Glass animé en courbe non linéaire. Contrôle optionnel direct du fader DSP de votre carte son USB (ex. **LEWITT CONNECT 6** — Enceintes / Casque 1 / Casque 2 / Loopback 1) avec affichage **dB + %** dans l'OSD et le Centre de contrôle.

- **🖥️ Bureau, Alt+Tab & Spotlight `Win+R`**
  Placement libre des icônes façon macOS + réorganisation/alignement, **icônes macOS optionnelles sur le bureau**, **icônes Fluent** dans les menus contextuels du bureau, glisser-déposer OLE, synchronisation automatique du fond d'écran sur plusieurs résolutions, sélecteur `Alt+Tab` Acrylique et boîte `Win+R` style Spotlight.

---

## Benchmarks vs. Windows 11 stock

Mesurés en direct et simultanément sous **Windows 11 x64 (`v3.10.0`, 24T Ryzen AI 9 HX 370, 31,1 Go RAM, Radeon 890M 2880×1800 @120Hz + RTX 5060 2560×1440 @180Hz)** :

| Indicateur | IslandShell `v3.10.0` *(repos + watchdog)* | Windows 11 stock\** *(en veille)* | Différence |
|---|---:|---:|---|
| **RAM privée (`PrivWS`)** | **86,2 Mo** | 209,4 Mo | **−59 % (−123 Mo)** |
| **Working Set total (`WS`)** | **200,3 Mo** | 662,8 Mo | **−70 % (−463 Mo)** |
| **Mémoire virtuelle (`Commit`)** | **173,4 Mo** | 466,5 Mo | **−63 % (−293 Mo)** |
| **Threads** *(après auto-release 15 s)* | **49 – 52** | 117 | **−56 % (−66 threads)** |
| **Handles noyau** | **1 481** | 5 582 | **−73 % (−4 100 handles)** |
| **Objets GDI** | **116** | 248 | **−53 % (−132 objets)** |
| **VRAM dédiée** | **61,4 Mo** | 98,0 Mo | **−37 % (−36,6 Mo)** |
| **VRAM partagée** | **5,6 Mo** | 1,3 Mo | +4,3 Mo |
| **CPU au repos (24T)** | **0,013 %** thread Dock · **0,43 %** total *(2 pilules 120/180 Hz)* | 0,00 % *(barre statique)* | +0,43 % *(widgets live)* |
| **Index PC complet** (`1 200 316` fichiers, `v2` mmap) | **75,68 Mo** disque · **0,19 ms** · **+0,15 Mo** privé | Service `SearchIndexer` | **Partagé Dock & Finder, 15–51 ms** |
| **MacFinder** (`Downloads`, 227 éléments) | **24,8 Mio** WS privé · **0,0 % CPU** | 133,6 Mio (`explorer.exe`) | **5,4× plus léger** |
| **MacActivityMonitor** (graphiques live) | **30,7 Mio** WS privé · **~0,3 % CPU** | 79,9 Mio · 6,1 % CPU (`Taskmgr.exe`) | **−61,5 % RAM, ~20× moins de CPU** |

<sub>\*Total Windows 11 stock mesuré simultanément en veille = `explorer.exe` + `StartMenuExperienceHost` + `SearchHost` + `ShellExperienceHost` (hors `TextInputHost`, `SearchIndexer` et `dwm.exe` partagés).</sub>

---

## Démarrage rapide

### 1. Télécharger et extraire
Récupérez la dernière archive `IslandShell-v*-win64.zip` sur [**Releases**](https://github.com/Petittux1/IslandShell/releases), faites **clic droit → Tout extraire** dans un dossier fixe (ex. `C:\Tools\IslandShell\`). Contenu inclus :
- **`Install-IslandShell.cmd`** & **`Restore-Windows.cmd`** *(installation / restauration en 1 clic)*
- `MacIslandDock.exe`, `MacIslandDock_uiaccess.exe`, `MacIslandLauncher.exe`, `MacAnimHook.dll`
- `MacFinder.exe`, `MacActivityMonitor.exe`, `MacTerminal.exe`
- `icons\macos\` *(pack d'icônes macOS clair & sombre optionnel)*
- `scripts\` (`install_uiaccess.ps1`, `toggle_shell.ps1`, `reload_shell.ps1`, `toggle_default_finder.ps1`, `debloat.ps1`, `uninstall.ps1`)

### 2. Choisir votre mode

#### Option A — Tester sans risque en 10 secondes *(conserve `explorer.exe`)*
Double-cliquez sur **`MacIslandDock.exe`** depuis le dossier extrait (ou lancez `.\MacIslandDock.exe --hide-taskbar` pour masquer la barre des tâches Windows).

#### Option B — Mode Shell complet *(Recommandé, remplace `explorer.exe` — aucun terminal requis)*
1. Double-cliquez sur **`Install-IslandShell.cmd`** et acceptez la demande Administrateur.
   *(Débloque automatiquement les fichiers téléchargés, crée un certificat local de confiance, signe et installe **les 6 binaires** + les icônes macOS dans `$env:ProgramFiles\MacIslandDock\`, configure `Winlogon\Shell` et propose de définir MacFinder par défaut.)*
2. **Déconnectez-vous puis reconnectez-vous** *(ou redémarrez)* lorsque l'installateur vous le propose, afin de remplacer proprement `explorer.exe`.

> **À savoir au premier lancement en mode `--shell` :**
> - **`Ctrl + Maj + Échap`** ouvre **MacActivityMonitor** (tandis que `Ctrl + Alt + Suppr` conserve volontairement le Gestionnaire des tâches Windows pour le secours d'urgence).
> - Les icônes du bureau démarrent avec une disposition neuve au premier passage en mode `--shell` — faites clic droit sur le bureau → **Réorganiser** ou déplacez-les librement ; leurs positions sont enregistrées automatiquement.

### 3. Revenir à Windows stock / Récupération d'urgence
- **Retour normal :** Double-cliquez sur **`Restore-Windows.cmd`** puis déconnectez-vous / reconnectez-vous.
- **Urgence :** Appuyez sur **`Ctrl + Maj + Échap`** → **Fichier → Exécuter une nouvelle tâche** → tapez **`explorer.exe`**. Un superviseur automatique relance aussi `explorer.exe` après 5 plantages en 60 secondes (`%LOCALAPPDATA%\MacIslandDock\crash.log`).
- **Quitter depuis le menu du Dock** en mode `--shell` relance Explorer pour la session en cours.
- **Désinstallation complète** (programmes, réglages, certificat, démarrage automatique, gestionnaire de dossiers) : prévisualisez avec `.\scripts\uninstall.ps1 -DryRun`, puis lancez `.\scripts\uninstall.ps1` dans un PowerShell Administrateur et tapez `UNINSTALL`.

<details>
<summary><b>⚙️ Commandes PowerShell optionnelles (Démarrage auto, Debloat, CLI)</b></summary>

<br>

```powershell
# Démarrage automatique aux côtés de Windows (mode app, conserve explorer.exe)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app

# Installation manuelle mode Shell complet (identique à Install-IslandShell.cmd, PowerShell Admin)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild

# Alternative sans UIAccess (déconnexion/reconnexion ensuite)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell

# Retour manuel vers Windows stock (identique à Restore-Windows.cmd)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock

# Lancement immédiat sans se déconnecter (PowerShell non-Admin ; redémarrage recommandé)
Start-Process "$env:ProgramFiles\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'

# Définir ou retirer MacFinder comme gestionnaire de dossiers par défaut (utilisateur courant)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode register
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode unregister

# Aperçu du debloat Windows réversible (lecture seule, sans droits admin)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Appliquer / Annuler (PowerShell Administrateur ; sauvegarde JSON complète automatique)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo
```

</details>

---

## Réglages, sauvegarde et partage

Dans les paramètres de l'Island, **Sauvegarde** : *Exporter* / *Importer* conservent la sauvegarde propre à l'Island. **Partager** enregistre les réglages Island + Dock, le thème et les apps épinglées dans un seul fichier à transmettre ; écrans, fichiers d'icônes/sons/fonds, chemins personnels et épingles avec arguments sont exclus. *Importer* accepte les deux ; avant d'importer un fichier partagé, les réglages actuels sont enregistrés dans `%LOCALAPPDATA%\MacIslandDock\before-import-<date>.txt`. **Réinitialiser le Dock** remet à zéro toutes les options du Dock, et rien d'autre.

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

#### MacFinder & MacActivityMonitor
| Raccourci | Action |
|---|---|
| `Clic molette` | Défilement automatique fluide (MacFinder & MacActivityMonitor) |
| `Ctrl + Molette` / `Ctrl + +` / `Ctrl + -` / `Ctrl + 0` | Zoom 6 niveaux (liste, grille ou Vue Photos) |
| `Espace` | Quick Look / Aperçu rapide (images, vidéo, texte, PDF natif) |
| `Ctrl + T` / `Ctrl + W` / `Ctrl + Tab` | Nouvel onglet / Fermer / Changer d'onglet |
| `Ctrl + L` ou `Alt + D` | Modifier le chemin ou lancer une commande (`wt`, `cmd`, `powershell`, `code .`, `%appdata%`) |
| `Ctrl + F` / `Ctrl + Maj + F` | Recherche récursive (`ext:`, `size:`, `date:`, `type:`) / Index USN PC complet (`pc:` ou `*`) |
| `F3` / `Tab` | Activer le double panneau / Changer de panneau |
| `Ctrl + H` | Afficher / masquer les fichiers cachés |
| `F2` / `Suppr` / `Maj + Suppr` / `Ctrl + Maj + N` | Renommer (lot sur multi-sélection) / Corbeille / Suppression définitive / Nouveau dossier |
| `Ctrl + Z` / `Ctrl + Y` | Annuler / Rétablir les opérations |
| `Ctrl + C` / `Ctrl + X` / `Ctrl + V` / `Ctrl + A` | Copier / Couper / Coller fichiers, capture PNG ou texte / Tout sélectionner |
| `Alt + Gauche` / `Alt + Droite` / `Retour arrière` | Précédent / Suivant / Dossier parent |

*(Les dégradés, la couleur d'accentuation, la transparence Acrylique, le pack d'icônes macOS, la Vue Photos et les boutons de fenêtre se configurent dans la page **Paramètres** intégrée de MacFinder et se synchronisent en direct avec MacActivityMonitor.)*

</details>

<details>
<summary><b>🛠️ Compiler depuis les sources</b></summary>

<br>

#### Prérequis
1. **Windows 11 (x64)**
2. **Clang 20+ (`x86_64-w64-mingw32`)** — utilise par défaut `C:\Program Files\Windhawk\Compiler\bin\clang++.exe` (modifiable via `-ClangPath` ou `$env:CLANG_PATH`).
3. **Python 3.10+** — applique les patchs sur le cœur amont et intègre `src/app.manifest`.
4. **`mac-island-dock.wh.cpp` amont (v4.0.0)** *(uniquement requis pour `-Target shell` ou `all`)* — installable via [Windhawk](https://windhawk.net) (`$env:MAC_ISLAND_SRC` si chemin personnalisé). `MacFinder`, `MacActivityMonitor` et `MacTerminal` se compilent sans aucun fichier externe.

```powershell
# Tout compiler (shell, launcher, MacAnimHook.dll, finder, monitor, terminal)
.\build.ps1 -Target all

# Compiler le shell UIAccess + launcher + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# Compiler uniquement MacFinder, MacActivityMonitor ou MacTerminal
.\build.ps1 -Target finder
.\build.ps1 -Target monitor
.\build.ps1 -Target terminal

# Installer la version UIAccess signée dans $env:ProgramFiles\MacIslandDock\
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild

# Remplacement à chaud des binaires *_new.exe (mode sans UIAccess)
.\scripts\reload_shell.ps1
```

</details>

<details>
<summary><b>🧩 Crédits et licence</b></summary>

<br>

| Composant | Origine | Auteur / Source | Notes |
|---|---|---|---|
| **Cœur Dynamic Island & Launcher** | Adapté (patch à la compilation) | **caliberda** — [Mac Island & Dock](https://github.com/cesarkali) ([site](https://island.caliberda.com.br), v4.0.0, GPL-3.0) | [`tools/prepare_island_core.py`](tools/prepare_island_core.py) retire les hooks Windhawk/Explorer, ajoute le rendu DirectComposition 180 Hz, unifie le pipeline Direct2D GPU, ajoute la recherche PC/Paramètres avec favoris, unifie EN/FR/ZH en direct et intègre les réglages Dock & Animations. |
| **XAML masquage auto de la barre des tâches** | Référence amont | **m417z** — [Windhawk](https://windhawk.net) / [GitHub](https://github.com/m417z) | Crédité dans `mac-island-dock.wh.cpp`. |
| **Liste debloat & parsing `Win+R`** | Concepts adaptés | **Lemxy** — [WinRust](https://github.com/Lemxy/WinRust) (MIT / Apache-2.0) | [`scripts/debloat.ps1`](scripts/debloat.ps1) et `SplitCommandLikeWinRust` dans [`src/run_dialog.cpp`](src/run_dialog.cpp). Aucun code Rust inclus. |
| **Optimisations Finder** | Concepts adaptés | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (MIT) | Cache de miniatures, aperçu EXIF/RAW, WinRT `NeighboringFilesQuery`, index NTFS USN sans élévation, `CopyFile2`/`DeleteFileW` parallèles, association dossier réversible et commandes/coller-en-fichier — codés nativement en C++23. |
| **Interface Finder & Vue Photos** | Inspiration design | **Koimsurai** — [Arke](https://github.com/Koimsurai/Arke) | Inspiration visuelle pour la refonte intérieure de MacFinder, la Vue Photos et les icônes de menu contextuel. |
| **WhiteSur Icon Theme** | Ressource optionnelle incluse | **vinceliuice** — [WhiteSur-icon-theme](https://github.com/vinceliuice/WhiteSur-icon-theme) (GPL-3.0) | Icônes `places`, `devices`, `mimetypes` et `apps` en PNG 256×256 sous `assets/icons/macos/`. Voir [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). |
| **mac-icons** | Ressource optionnelle incluse | **sameerasw** — [mac-icons](https://github.com/sameerasw/mac-icons) (CC0) | Icônes de dossiers macOS modernes normalisées en PNG 256×256 sous `assets/icons/macos/`. |
| **`MacFinder`, `MacActivityMonitor`, Dock, Shell Host, Icônes du bureau, Moteur d'animations, `MacAnimHook.dll`, Audio DSP, OSD volume, Alt+Tab, Thème Liquid Glass** | **Original** | Ce dépôt | Écrits en C++23 + Win32 / Direct2D / D3D11 / DirectComposition. |

</details>

---

## Licence

Distribué sous licence **GNU General Public License v3.0 (GPL-3.0)** conformément au projet amont *Mac Island & Dock*. Voir [`LICENSE`](LICENSE) et [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
