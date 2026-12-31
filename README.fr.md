<div align="center">

# IslandShell

**Un environnement de bureau Windows 11 (x64) inspiré de macOS, natif en C++23, ultra-léger et tout en verre liquide sombre.**
<sub>*Anciennement Mac Island & Dock Standalone*</sub>

[![Release](https://img.shields.io/github/v/release/Petittux1/IslandShell?style=flat-square&color=0A84FF&label=Release)](https://github.com/Petittux1/IslandShell/releases/latest)
[![Downloads](https://img.shields.io/github/downloads/Petittux1/IslandShell/total?style=flat-square&color=30D158&label=T%C3%A9l%C3%A9chargements)](https://github.com/Petittux1/IslandShell/releases)
[![GitCode Mirror](https://img.shields.io/badge/Miroir%20Chine-GitCode-FF4D4F?style=flat-square)](https://gitcode.com/Petittux/IslandShell)
[![Stars](https://img.shields.io/github/stars/Petittux1/IslandShell?style=flat-square&color=FFD60A&label=Stars)](https://github.com/Petittux1/IslandShell/stargazers)
[![Platform](https://img.shields.io/badge/Platform-Windows%2011%20x64-0A84FF?style=flat-square&logo=windows11&logoColor=white)](https://github.com/Petittux1/IslandShell/releases)
[![RAM](https://img.shields.io/badge/WS--60%25_vs_Win11-30D158?style=flat-square)](#benchmarks-vs-windows-11-stock)
[![VRAM](https://img.shields.io/badge/VRAM--38%25-30D158?style=flat-square)](#benchmarks-vs-windows-11-stock)
[![Handles](https://img.shields.io/badge/Handles--70%25-30D158?style=flat-square)](#benchmarks-vs-windows-11-stock)
[![License](https://img.shields.io/badge/License-GPL--3.0-FF9F0A?style=flat-square)](LICENSE)

[English](README.md) · [简体中文](README.zh-CN.md) · **Français**

<br>

<img src="docs/social_preview_fr.png" alt="Bureau IslandShell avec Dynamic Island, MacFinder, MacActivityMonitor, MacTerminal et le Dock macOS" width="100%">

<br>

<table>
  <tr>
    <td align="center" width="50%">
      <img src="docs/demos/window_animations.gif" alt="Animations GPU de fenêtres — ouverture depuis le Dock et fermeture Thanos Dust" width="100%">
      <br><sub><b>Animations GPU — Ouverture &amp; Thanos Dust</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/demos/live_themes_hyperglass.gif" alt="Dégradés Zen/Arc et HyperGlass synchronisés en direct sur Finder, Moniteur et Terminal" width="100%">
      <br><sub><b>Dégradés &amp; HyperGlass synchronisés en direct</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="50%">
      <img src="docs/demos/island_and_dock.gif" alt="Dynamic Island météo et Dock macOS icônes sombres" width="100%">
      <br><sub><b>Dynamic Island &amp; Dock macOS (icônes claires / sombres)</b></sub>
    </td>
    <td align="center" width="50%">
      <img src="docs/demos/finder_showcase.gif" alt="MacFinder vue Photos, aile d'aperçu flottante et menus Liquid Glass" width="100%">
      <br><sub><b>MacFinder — Aile d'aperçu &amp; menus Liquid Glass</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="52%">
      <img src="docs/demos/island_panels.gif" alt="Gros plan sur les panneaux de la Dynamic Island — compagnon, calendrier, CPU/RAM/VRAM/réseau et contrôles" width="100%">
      <br><sub><b>Dynamic Island — Compagnon, calendrier &amp; stats en direct</b></sub>
    </td>
    <td align="center" width="48%">
      <img src="docs/screenshots/finder_print.png" alt="Dialogue d'impression natif MacFinder avec aperçu" width="100%">
      <br><sub><b>MacFinder — Aperçu et paramètres d'impression natifs</b></sub>
    </td>
  </tr>
  <tr>
    <td align="center" width="48%">
      <img src="docs/screenshots/updater.png" alt="MacUpdater — Mises à jour intégrées via GitHub et miroir Chine GitCode" width="100%">
      <br><sub><b>MacUpdater — Mises à jour intégrées (GitHub &amp; miroir GitCode)</b></sub>
    </td>
    <td align="center" width="52%">
      <img src="docs/screenshots/snip_toolbar.jpg" alt="Barre d'enregistrement MacSnip 30/50/60/120 FPS avec audio système et micro" width="100%">
      <br>
      <img src="docs/screenshots/snip_trimmer.jpg" alt="Éditeur vidéo intégré MacSnip avec audio synchronisé" width="100%">
      <br><sub><b>MacSnip — Enregistreur 30/50/60/120 FPS (Système + Micro) &amp; éditeur vidéo</b></sub>
    </td>
  </tr>
</table>

</div>

---

## Présentation

Utilisable aux côtés de Windows (`--hide-taskbar`) ou en remplacement complet d'`explorer.exe` comme `Winlogon\Shell` (`--shell`), **sans Windhawk à l'exécution**. Vous profitez d'une interface **Liquid Glass / HyperGlass** sombre unifiée, d'un Finder personnalisé, d'un Moniteur d'activité, d'un Terminal ConPTY, d'animations GPU fluides et d'une recherche instantanée sur tout le PC, le tout en consommant **60 % de RAM totale (Working Set) en moins, 59 % de Commit en moins, 38 % de VRAM dédiée en moins et 70 % de handles en moins** que le shell Windows 11 d'origine — même avec le Dock HyperGlass, HyperMouse, les deux Islands actives, le compagnon, les animations de fenêtres et les icônes macOS activés.

> **Langue unifiée en direct :** Changer la langue dans les **paramètres de l'Island** met instantanément à jour l'Island, le Dock, le Bureau, le Launcher, `MacFinder`, `MacActivityMonitor`, `MacTerminal`, `MacSnip`, `MacUpdater`, l'OSD volume et `Win+R` (**Français**, **English**, **简体中文**).

**Pour qui ?** Pour tous ceux qui cherchent une suite de personnalisation Windows 11 open source et un remplacement d'`explorer.exe` en **C++23 / Win32 / Direct2D** natif — sans lourdeur Electron/WebView2, sans Windhawk en tâche de fond et réversible vers Windows stock à tout moment.

---

## Points forts

- **🏝️ Dynamic Island & Launcher (Cœur `v4.0.0`)**
  Rendu GPU DirectComposition (`WS_EX_NOREDIRECTIONBITMAP`) pour les pilules Island, la bannière et les 56 panneaux jusqu'à **180 Hz** (zéro flash Liquid Glass, instantané ouverture/fermeture, **trim VRAM différé 5 s** après fermeture des panneaux). **Fréquence d'animation indépendante par écran** (`Écran / 144 / 120 / 90 / 60 / 30 FPS`), pipeline Direct2D GPU unifié multi-thread, fusion des ticks 1 Hz et sondes système espacées à 5 s, **barre IME chinoise centrée** dans le Launcher, **paroles universelles en direct** (QQ Music Smartbox, NetEase Cloud Music & LRCLIB avec matching chinois trad./simp. et accents, 0 coût au repos), **mixeur de volume par application**, **compagnon Island** basse consommation (fenêtre dédiée), météo, notifications, contrôles OBS/micro/bureaux virtuels, zone de notification réorganisable, Centre de contrôle avec **luminosité multi-écrans** (écran interne + écrans externes DDC/CI), recherche de fichiers PC & **`MacTerminal`**, **Exécuter en administrateur** (`Ctrl+Maj+Entrée` ou bouton bouclier) dans la recherche du Launcher pour `MacTerminal`, `MacSnip` et les outils système, et **recherche des paramètres Windows** avec favoris.

- **🚀 Dock macOS autonome**
  Dock flottant Liquid Glass ou **HyperGlass réel** (attachement asynchrone non bloquant 0 ms + libération GPU/VRAM en 2 temps après 45 s masqué — coût nul au repos face au Liquid Glass) avec **pack d'icônes macOS optionnel (modes clair & sombre)** pour le Dock, le Finder et le Bureau (icônes sombres personnalisées & surcharges `%APPDATA%\MacIslandDock\icons\`), **points indicateurs multi-fenêtres** (jusqu'à 4 points : blanc = ouverte, bleu = réduite) et **sélecteur de fenêtres au survol Liquid Glass à coût nul au repos** (`DwmRegisterThumbnail`, badge *Réduit* traduit, restauration/fermeture immédiate). Révélation/survol sans latence, **garde plein écran & option Afficher sur fenêtres agrandies**, icônes auto-réparatrices (apps UWP / auto-mises à jour), **taille d'icônes indépendante par écran**, raccourcis système librement réorganisables (Finder, Moniteur d'activité, Terminal, Corbeille) et **icônes Segoe Fluent** dans tous les menus contextuels.

- **✨ Animations de fenêtres GPU *(optionnel, désactivé par défaut)***
  18 effets Direct3D 11 + DirectComposition avec **curseurs de durée indépendants (`100–800 ms`)** pour l'ouverture, la réduction/restauration et la fermeture :
  - **Ouverture (6) :** Pop depuis le Dock, Génie depuis le Dock, Ressort, Glissé 3D (KDE), Volet 3D (macOS), Onde liquide *(lancement sans flash)*
  - **Réduction / Restauration (5) :** Ressort, Ressort Dock, Génie macOS (48 bandes), Glissé 3D (KDE), Pliage Origami
  - **Fermeture (7) :** Désintégration, Poussière, Éclats de verre, TV rétro, Ressort & Fondu, Flammes, Glissé 3D (KDE)
  - **Bascule Alt+Tab :** légère inclinaison 3D
  - Repose sur `MacAnimHook.dll` (15 Ko, signé, **totalement déchargé** lorsque l'option est désactivée) et un cache persistant de shaders DXBC (`anim_shaders.bin`). Son device D3D11 est **isolé de Direct2D avec trim VRAM à 5 s + libération complète GPU/threads après 45 s d'inactivité** (0 thread/VRAM au repos, aucune interférence avec les icônes).

- **📁 MacFinder (`MacFinder.exe`)**
  **Vues 100 % Direct2D virtualisées** avec défilement fluide natif **60–240 Hz** et **clic molette auto-scroll**. **Interface inspirée d'Arke/Arc & page Paramètres intégrée** : **dégradés d'arrière-plan multi-stops façon Zen/Arc**, **couleur d'accentuation personnalisable**, fonds **Opaque / Acrylique / HyperGlass** réglables (**bandeau de diagnostic Transparence Windows en 1 clic** lorsque `EnableTransparency = 0` / Économiseur d'énergie / Contraste élevé bloque l'Acrylique et le Liquid Glass de l'Island, rafraîchissement live sur `WM_SETTINGCHANGE`/`WM_POWERBROADCAST`, et **fallback Acrylique automatique Windows 10 / Win11 21H2** via `SetWindowCompositionAttribute` — jamais exécuté sur Win11 22H2+), **pack d'icônes macOS optionnel** (dossiers, fichiers, bureau), **options du menu contextuel** (afficher/masquer les entrées optionnelles comme Xiaomi Share, désactivé par défaut), carte **Mises à jour**, et **boutons de fenêtre personnalisables** (pastilles Liquid Glass macOS ou glyphes vectoriels Windows sans bordure avec halo radial au survol + ordre entièrement personnalisable). Inclut les **actions de clic droit sur les disques** (**Ce PC** et **barre latérale** : **Éjecter** en sécurité pour clés USB, disques externes, cartes SD, optiques/ISO avec libération auto des handles, **Renommer…** via `F2` avec élévation UAC si besoin et **Formater…** via `SHFormatDrive` protégé sur le disque système), le **dialogue d'impression natif avec aperçu** (`Clic droit → Imprimer…` ou `Ctrl+P`, aperçu papier temps réel, **Préférences…** du pilote, plage de pages, copies/assemblage, format, orientation, échelle, marges, couleur/N&B, recto-verso ; rendu GDI natif pour images, multi-photos, PDF haute résolution et texte/code, plus Office/verbes shell), l'**Étagère (Shelf)**, le **panneau de filtres visuels**, les **espaces d'onglets**, le **glisser d'onglet vers écran scindé**, la **Vue Photos** avec montée en qualité HD progressive, le **volet d'aperçu flottant latéral** (superposition auto en plein écran, **support complet HyperGlass**), **Quick Look (`Espace`)** avec **HyperGlass** et **navigation de pages PDF**, **renommage en lot**, **Annuler/Rétablir**, **calcul de la taille des dossiers**, **badges cloud**, recherche récursive (`ext:`, `size:`, `date:`, `type:`), index USN `v2` mappé en mémoire et partagé, **tags couleur**, **convertisseur média au clic droit**, **sous-menu `Nouveau ▸`** (dossier, texte, raccourci, etc.), **coller une capture/texte en fichier**, **analyse Microsoft Defender**, **double panneau (`F3`)**, onglets, barre de commandes (`wt`, `cmd`, `code .`, `%appdata%`), détection automatique des clouds (OneDrive, Google Drive, WPS Cloud), **moteur d'archives ZIP64/7-Zip/RAR** avec sous-menu unique `Compresser ▸`, glisser-déposer OLE et `Ctrl+V` fiables, association persistante *« Ouvrir avec → Toujours utiliser »*, surlignage depuis le navigateur et menus contextuels Liquid Glass avec icônes Fluent.

- **📊 MacActivityMonitor (`MacActivityMonitor.exe`)**
  **Liste de processus 100 % Direct2D virtualisée** avec défilement 60–240 Hz et **clic molette auto-scroll**, graphiques en direct 60 s CPU (global + par cœur), mémoire, multi-GPU (DXGI + PDH), disque et réseau, **Mode Efficacité (EcoQoS)**, **Arrière-plan discret** (ralentit les apps cochées tant que le Moniteur est ouvert), **affinité CPU** & gestion des cœurs hybrides P/E, **Exécuter une nouvelle tâche**, gestion du démarrage en 1 clic, raccourci de secours vers `Taskmgr.exe`, et **synchronisation en direct des dégradés, de la couleur d'accentuation, des fonds Opaque / Acrylique / HyperGlass et des boutons de fenêtre** avec MacFinder.

- **⌨️ MacTerminal (`MacTerminal.exe`)**
  Terminal GPU natif ConPTY (PowerShell, PowerShell 7, CMD) avec onglets, volets scindés, fonds Opaque / Acrylique / HyperGlass, recherche dans le Launcher et menus en anglais, français et chinois.

- **✂️ MacSnip (`MacSnip.exe`)**
  Outil natif C++23 de capture d'écran et d'enregistrement vidéo GPU H.264 en **30 / 50 / 60 / 120 FPS** (WGC + NV12 + audio système WASAPI AAC continu + **interrupteur micro et sélection du périphérique d'entrée WASAPI** mixé en direct en AAC, **coût nul au repos**). Modes **Région / Fenêtre / Plein écran**, barre de confirmation toujours accessible, interface Liquid Glass synchronisée au thème du Finder (`WDA_EXCLUDEFROMCAPTURE`), **mini-éditeur de découpe intégré** (vignettes, poignées Début/Fin, aperçu, **lecture audio WASAPI synchronisée**, **Muet (`M`)**, **recherche précise à l'image près**, Remplacer / Enregistrer sous), **`Win+Maj+S`**, **`Print Screen`**, recherche dans le Launcher et **`Éditer la vidéo…`** au clic droit dans MacFinder et sur le Bureau.

- **🧰 IslandShell-Setup & MacUpdater (`IslandShell-Setup.exe` & `MacUpdater.exe`)**
  Installateur graphique et mise à jour intégrée en C++23 natif avec **transparence Windows Acrylic unifiée** (`0 %` de coût CPU/RAM/GPU au repos) partageant le même moteur d'installation. **`IslandShell-Setup.exe`** fonctionne **hors-ligne** (depuis le ZIP) et **en ligne** (~560 Ko via GitHub ou le miroir Chine GitCode) : choix **Mode Shell *(Recommandé)*** / **Mode App**, **bascule Shell ↔ App en 1 clic**, réparation, activation auto de la transparence Windows et désinstallation. **`MacUpdater.exe`** **conserve automatiquement votre mode Shell ou App**, supporte **Auto (GitHub → GitCode)**, **GitHub Releases** et **GitCode (Chine, sans VPN)** avec **vérification SHA-256** (`bcrypt`) et vérification quotidienne silencieuse optionnelle. Accessible depuis le **menu clic droit du Dock**, **Finder → Paramètres → Mises à jour** et le **Launcher**.

- **🧩 Également inclus**
  Fond **HyperGlass** réel (exclusion WGC visible dans les captures & gel hors focus sur Dock, MacFinder, MacActivityMonitor, MacTerminal), flou de mouvement du curseur **HyperMouse** optionnel (`1,8 Mo`, `0,01 %` CPU au repos, `0,0 Mo` VRAM, pause auto pendant glisser et plein écran), ancrage **Win+Flèches / Win+M** (`--shell`), **Sauvegarde & Partage** de configuration, `scripts/debloat.ps1` réversible et `scripts/uninstall.ps1`.

- **🎛️ Interface audio matérielle & OSD volume Liquid Glass**
  Molette de volume clavier et touches média natives en mode `--shell` avec un HUD Liquid Glass animé en courbe non linéaire. Contrôle optionnel direct du fader DSP de votre carte son USB (ex. **LEWITT CONNECT 6** — Enceintes / Casque 1 / Casque 2 / Loopback 1) avec affichage **dB + %** dans l'OSD et le Centre de contrôle.

- **🖥️ Bureau, Alt+Tab & Spotlight `Win+R`**
  Placement libre des icônes façon macOS + réorganisation/alignement, **icônes macOS optionnelles sur le bureau**, **icônes Fluent** dans les menus contextuels du bureau, glisser-déposer OLE, synchronisation automatique du fond d'écran sur plusieurs résolutions, sélecteur `Alt+Tab` Acrylique et boîte `Win+R` style Spotlight.

---

## Benchmarks vs. Windows 11 stock

Mesurés en direct et simultanément sous **Windows 11 x64 (`v4.1.1`, 24T Ryzen AI 9 HX 370, 31,1 Go RAM, Radeon 890M 2880×1800 @120Hz + RTX 5060 2560×1440 @180Hz)** avec **toutes les options activées** (Dock **HyperGlass**, HyperMouse, animations de fenêtres, double Island 120/180 Hz + compagnon + icônes macOS) :

| Indicateur | IslandShell `v4.1.1` *(shell + watchdog + HyperMouse)* | Windows 11 stock\** *(en veille)* | Différence |
|---|---:|---:|---|
| **Working Set total (`WS`)** | **245,6 Mo** *(251,0 Mo Liquid Glass)* | 618,3 Mo *(696,1 Mo avec `ShellHost`)* | **−60 % (−373 Mo)** |
| **Mémoire virtuelle (`Commit`)** | **208,5 Mo** *(211,4 Mo Liquid Glass)* | 506,3 Mo *(563,0 Mo avec `ShellHost`)* | **−59 % (−298 Mo)** |
| **RAM privée (`PrivWS`)** | **107,5 Mo** *(107,0 Mo Liquid Glass)* | 139,2 Mo | **−23 % (−32 Mo)** |
| **VRAM dédiée** | **72,1 Mo** *(HyperGlass repos ; 99,6 Mo Liquid Glass\*\*)* | 116,0 Mo *(126,4 Mo avec `ShellHost`)* | **−38 % (−44 Mo)** |
| **VRAM partagée** | **7,3 Mo** | 1,1 – 2,7 Mo | +4,6 – 6,2 Mo |
| **Threads** | **67** *(66 Liquid Glass)* | 158 *(176 avec `ShellHost`)* | **−58 % (−91 threads)** |
| **Handles noyau** | **1 891** | 6 228 *(7 045 avec `ShellHost`)* | **−70 % (−4 337 handles)** |
| **Objets GDI** | **130** | 236 | **−45 % (−106 objets)** |
| **CPU au repos (24T)** | **0,67–0,85 %** shell · **0,00 %** watchdog · **0,01–0,04 %** HyperMouse | 0,00 % *(barre statique)* | +0,67–0,85 % *(widgets 120/180 Hz + compagnon)* |
| **HyperMouse** | **1,8 Mo** PrivWS · **0,0 Mo VRAM** · **1 thread** | — | Coût nul au repos |
| **Index PC complet** (`v2` mmap) | **76,8 Mio** disque · partagé Dock & Finder | Service `SearchIndexer` | Recherche locale instantanée |
| **MacFinder** (`Downloads`, 257 éléments, stabilisé) | **42,0 Mo** PrivWS · **92,6 Mo** WS · **0,00 % CPU** · **32,6 Mo** VRAM | 192,3 Mo WS (`explorer.exe`) | **−52 % WS, 0 % CPU au repos** |
| **MacActivityMonitor** (graphiques live) | **44,1 Mo** PrivWS · **96,4 Mo** WS · **0,08 % CPU** · **32,4 Mo** VRAM | ~80 Mo · ~6 % CPU (`Taskmgr.exe`) | **~75× moins de CPU au repos** |
| **MacTerminal** (ConPTY + PowerShell) | **21,4 Mo** PrivWS · **61,9 Mo** WS · **0,05 % CPU** · **15,4 Mo** VRAM | — | Terminal GPU natif ultra-léger |

<sub>\*Total Windows 11 stock mesuré simultanément en veille = `explorer.exe` + `StartMenuExperienceHost` + `SearchHost` + `ShellExperienceHost` (hors `ShellHost`, `TextInputHost`, `SearchIndexer` et `dwm.exe`). \*\*La libération en 2 temps d'HyperGlass (surfaces immédiates + device D3D11 après 45 s masqué) et le `IDXGIDevice3::Trim()` différé 5 s réduisent la VRAM au repos de **−79 %** vs avant optimisation (`346,6 Mo` → `72,1 Mo`) ; la mesure Liquid Glass à 99,6 Mo a été prise juste après l'ouverture/fermeture des Paramètres.</sub>

---

## Démarrage rapide

### Option 1 — Installateur en 1 clic (`IslandShell-Setup.exe`, Recommandé — sans terminal)
1. Téléchargez **`IslandShell-Setup.exe`** *(~560 Ko, installateur en ligne)* sur [**GitHub Releases**](https://github.com/Petittux1/IslandShell/releases) — ou sur le [**miroir Chine GitCode**](https://gitcode.com/Petittux/IslandShell/tree/releases) *(accès rapide en Chine sans VPN)* — **ou** extrayez `IslandShell-v*-win64.zip` et double-cliquez sur `IslandShell-Setup.exe` pour installer hors-ligne.
2. Choisissez **Mode Shell *(Recommandé)*** *(remplace `explorer.exe`, empreinte RAM/VRAM minimale)* ou **Mode App** *(aux côtés d'Explorer avec barre des tâches masquée)*.
3. Cochez si besoin **Définir MacFinder comme explorateur par défaut** et **Activer la transparence Windows** *(proposé automatiquement si désactivée)*. En mode en ligne, choisissez la source (**Auto / GitHub / GitCode CN**).
4. Cliquez sur **Installer IslandShell**. L'assistant débloque les fichiers, crée un certificat local de confiance, signe et installe **les 10 binaires** + les icônes macOS dans `$env:ProgramFiles\MacIslandDock\`, et applique le mode choisi.
5. **Déconnectez-vous puis reconnectez-vous** *(ou redémarrez)* lorsque l'installateur vous le propose, afin de remplacer proprement `explorer.exe`.

> **Maintenance intégrée dans `IslandShell-Setup.exe` :** relancez-le à tout moment pour **basculer Shell ↔ App en 1 clic**, **Réinstaller / Réparer** ou **Désinstaller et restaurer Windows**.

### Option 2 — Portable / Tester sans risque en 10 secondes *(conserve `explorer.exe`)*
Téléchargez `IslandShell-v*-win64.zip` sur [**GitHub Releases**](https://github.com/Petittux1/IslandShell/releases) ou [**GitCode**](https://gitcode.com/Petittux/IslandShell/tree/releases), faites **clic droit → Tout extraire** dans un dossier fixe (ex. `C:\Tools\IslandShell\`), puis double-cliquez sur **`MacIslandDock.exe`** *(ou lancez `.\MacIslandDock.exe --hide-taskbar` pour masquer la barre des tâches Windows)*.

**Contenu de l'archive Release :**
- **`IslandShell-Setup.exe`** *(installateur graphique Acrylic — mode Shell recommandé ou mode App, hors-ligne & en ligne)*
- **`Install-IslandShell.cmd`** & **`Restore-Windows.cmd`** *(installation / restauration CLI classique en 1 clic)*
- **`CHANGELOG.md`** *(historique complet séparant clairement les ajouts de **Petittux** du socle original de **caliberda**)*
- `MacIslandDock.exe`, `MacIslandDock_uiaccess.exe`, `MacIslandLauncher.exe`, `MacAnimHook.dll`
- `MacFinder.exe`, `MacActivityMonitor.exe`, `MacTerminal.exe`, `MacSnip.exe`, `MacUpdater.exe`
- `icons\macos\` *(pack d'icônes macOS clair & sombre optionnel)*
- `scripts\` (`install_uiaccess.ps1`, `toggle_shell.ps1`, `reload_shell.ps1`, `toggle_default_finder.ps1`, `debloat.ps1`, `uninstall.ps1`)

> **Astuce transparence :** Si l'Acrylique ou le Liquid Glass de l'Island paraît gris plat opaque sous Windows 11, les effets de transparence Windows (`EnableTransparency`) ou l'Économiseur d'énergie sont désactivés (fréquent avec *« Ajuster afin d'obtenir les meilleures performances »*). Ouvrez **MacFinder → Paramètres → Verre & Arrière-plan** puis cliquez sur **Activer** (1 clic, effet immédiat), ou activez *Paramètres Windows → Personnalisation → Couleurs → Effets de transparence*.

> **À savoir au premier lancement en mode `--shell` :**
> - **`Ctrl + Maj + Échap`** ouvre **MacActivityMonitor** (tandis que `Ctrl + Alt + Suppr` conserve volontairement le Gestionnaire des tâches Windows pour le secours d'urgence).
> - Les icônes du bureau démarrent avec une disposition neuve au premier passage en mode `--shell` — faites clic droit sur le bureau → **Réorganiser** ou déplacez-les librement ; leurs positions sont enregistrées automatiquement.

### Mettre à jour IslandShell
- **Mise à jour intégrée en 1 clic (`v4.3.0+`, recommandé) :** Lancez **Vérifier les mises à jour** depuis le **menu clic droit du Dock**, **Finder → Paramètres → Mises à jour** ou la **recherche du Launcher**. Choisissez **Auto**, **GitHub** ou **GitCode (Chine / sans VPN)** et cliquez sur **Mettre à jour** — `MacUpdater.exe` télécharge l'archive, vérifie son SHA-256 et applique la mise à jour en **conservant votre mode Shell ou App**, vos réglages et vos épingles.
- **Mise à jour manuelle (depuis `< v4.3.0`) :** Téléchargez le dernier `.zip` ou **`IslandShell-Setup.exe`** sur [GitHub Releases](https://github.com/Petittux1/IslandShell/releases) ou [GitCode](https://gitcode.com/Petittux/IslandShell/tree/releases) puis lancez **Réinstaller** (ou `Install-IslandShell.cmd`).

### Revenir à Windows stock / Récupération d'urgence
- **Retour normal :** Lancez **`IslandShell-Setup.exe` → Désinstaller** (ou double-cliquez sur **`Restore-Windows.cmd`**) puis déconnectez-vous / reconnectez-vous.
- **Urgence :** Appuyez sur **`Ctrl + Maj + Échap`** → **Fichier → Exécuter une nouvelle tâche** → tapez **`explorer.exe`**. Un superviseur automatique relance aussi `explorer.exe` après 5 plantages en 60 secondes (`%LOCALAPPDATA%\MacIslandDock\crash.log`).
- **Quitter depuis le menu du Dock** en mode `--shell` relance Explorer pour la session en cours.
- **Désinstallation complète** (programmes, réglages, certificat, démarrage automatique, gestionnaire de dossiers) : prévisualisez avec `.\scripts\uninstall.ps1 -DryRun`, puis lancez `.\scripts\uninstall.ps1` dans un PowerShell Administrateur et tapez `UNINSTALL`.

<details>
<summary><b>⚙️ Commandes PowerShell optionnelles (Démarrage auto, Debloat, CLI)</b></summary>

<br>

```powershell
# Démarrage automatique aux côtés de Windows (mode app, conserve explorer.exe)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode app

# Installation manuelle mode Shell complet, interactive comme Install-IslandShell.cmd (PowerShell Admin)
# Propose de redémarrer à la fin (REDÉMARRAGE REQUIS pour remplacer proprement explorer.exe)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -Interactive

# Installation silencieuse : aucune invite, aucun redémarrage ; ignore l'étape debloat optionnelle
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -NoReboot -SkipUnbloat

# Installer puis appliquer / restaurer le debloat Windows réversible (opt-in explicite, jamais silencieux)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -Unbloat
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\install_uiaccess.ps1 -SkipBuild -RestoreUnbloat

# Alternative sans UIAccess (déconnexion/reconnexion ensuite)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode shell

# Retour manuel vers Windows stock (identique à Restore-Windows.cmd)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_shell.ps1 -Mode stock

# Lancement immédiat sans se déconnecter (PowerShell non-Admin ; redémarrage recommandé)
Start-Process "$env:ProgramFiles\MacIslandDock\MacIslandLauncher.exe" -ArgumentList '--shell', '--no-startup'

# Définir ou retirer MacFinder comme gestionnaire de dossiers par défaut (utilisateur courant)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode register
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\toggle_default_finder.ps1 -Mode unregister

# État actuel du debloat (lecture seule)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Status

# Aperçu du debloat Windows réversible (lecture seule, sans droits admin)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Preview

# Appliquer / Annuler (PowerShell Administrateur ; sauvegarde JSON complète automatique)
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Apply
powershell -NoProfile -ExecutionPolicy Bypass -File .\scripts\debloat.ps1 -Undo
```

</details>

---

## Réglages, profils intégrés, sauvegarde et partage

- **Profils intégrés** (*Paramètres de l'Island → Général → Préréglages intégrés*) : basculez entre **Performance** *(pilule Liquid Glass légère, suite Acrylique, effets désactivés)* et **Profil du créateur Petittux** *(configuration complète d'Antoine : HyperGlass, dégradé Zen bleu/violet, pack d'icônes macOS sombres, animations GPU, HyperMouse, compagnon flamme)*. Sauvegarde automatique effectuée avant chaque application.
- **Sauvegarde & Partage** : *Exporter* / *Importer* conservent la sauvegarde propre à l'Island. **Partager** enregistre les réglages Island + Dock, le thème et les apps épinglées dans un seul fichier à transmettre ; écrans, fichiers d'icônes/sons/fonds, chemins personnels et épingles avec arguments sont exclus. *Importer* accepte les deux ; avant d'importer un fichier partagé, les réglages actuels sont enregistrés dans `%LOCALAPPDATA%\MacIslandDock\before-import-<date>.txt`. **Réinitialiser le Dock** remet à zéro toutes les options du Dock, et rien d'autre.
- **Historique complet & crédits :** voir [CHANGELOG.md](CHANGELOG.md) *(sépare clairement les ajouts de **Petittux** du socle original **Mac Island & Dock** de **caliberda**)*.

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
| `Win + Flèches` / `Win + M` | Ancrer la fenêtre active / Tout réduire |
| `Win + I` | Ouvrir les paramètres Windows |
| `Win + Maj + S` / `Print Screen` | Ouvrir **MacSnip** (capture &amp; vidéo 30/50/60/120 FPS) |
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
| `F2` / `Suppr` / `Maj + Suppr` / `Ctrl + Maj + N` | Renommer un fichier ou disque (lot sur multi-sélection) / Corbeille / Suppression définitive / Nouveau dossier |
| `Ctrl + P` | Dialogue d'impression natif avec aperçu (images, multi-photos, PDF, texte/code, Office) |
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
4. **`mac-island-dock.wh.cpp` amont (v4.0.0)** *(uniquement requis pour `-Target shell` ou `all`)* — installable via [Windhawk](https://windhawk.net) (`$env:MAC_ISLAND_SRC` si chemin personnalisé). `MacFinder`, `MacActivityMonitor`, `MacTerminal`, `MacSnip` et `MacUpdater` se compilent sans aucun fichier externe.

```powershell
# Tout compiler (shell, launcher, MacAnimHook.dll, finder, monitor, terminal, snip, updater)
.\build.ps1 -Target all

# Compiler le shell UIAccess + launcher + MacAnimHook.dll
.\build.ps1 -Target shell -OutputName 'MacIslandDock_uiaccess.exe' -UiAccess

# Compiler uniquement MacFinder, MacActivityMonitor, MacTerminal, MacSnip ou MacUpdater
.\build.ps1 -Target finder
.\build.ps1 -Target monitor
.\build.ps1 -Target terminal
.\build.ps1 -Target snip
.\build.ps1 -Target updater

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
| **Optimisations Finder & Verre** | Concepts adaptés | **gelenmedya** — [rustyfiles](https://github.com/gelenmedya/rustyfiles) (MIT) | Cache de miniatures, aperçu EXIF/RAW, WinRT `NeighboringFilesQuery`, index NTFS USN sans élévation, `CopyFile2`/`DeleteFileW` parallèles, association dossier réversible, commandes/coller-en-fichier, ainsi que les concepts HyperGlass/HyperMouse/Étagère/Terminal — codés nativement en C++23. |
| **Interface Finder & Vue Photos** | Inspiration design | **Koimsurai** — [Arke](https://github.com/Koimsurai/Arke) | Inspiration visuelle pour la refonte intérieure de MacFinder, la Vue Photos et les icônes de menu contextuel. |
| **WhiteSur Icon Theme** | Ressource optionnelle incluse | **vinceliuice** — [WhiteSur-icon-theme](https://github.com/vinceliuice/WhiteSur-icon-theme) (GPL-3.0) | Icônes `places`, `devices`, `mimetypes` et `apps` en PNG 256×256 sous `assets/icons/macos/`. Voir [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md). |
| **mac-icons** | Ressource optionnelle incluse | **sameerasw** — [mac-icons](https://github.com/sameerasw/mac-icons) (CC0) | Icônes de dossiers macOS modernes normalisées en PNG 256×256 sous `assets/icons/macos/`. |
| **`MacFinder`, `MacActivityMonitor`, `MacTerminal`, `MacSnip`, `MacUpdater`, Dock, Shell Host, Icônes du bureau, Moteur d'animations, `MacAnimHook.dll`, HyperGlass, HyperMouse, Audio DSP, OSD volume, Alt+Tab, Thème Liquid Glass** | **Original** | Ce dépôt | Écrits en C++23 + Win32 / Direct2D / D3D11 / DirectComposition / ConPTY. |

</details>

---

## Licence

Distribué sous licence **GNU General Public License v3.0 (GPL-3.0)** conformément au projet amont *Mac Island & Dock*. Voir [`LICENSE`](LICENSE) et [`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).
