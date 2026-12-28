<div align="center">

# <img src="images/webfront-icon.svg" width="24" height="24" alt=""> BareNative WebFront

**L’interface graphique native qui manquait au C++. La vitesse du GPU, des interfaces modernes, une bibliothèque C++23 header-only.**

Ce n’est pas un outil pour faire des sites web : c’est la fenêtre de votre application C++. Votre moteur y dessine à sa propre cadence, avec Vulkan ou Metal. Par-dessus la scène ou à côté, une interface animée en TypeScript, avec React ou les paquets navigateur de votre choix, affichée par le moteur web déjà présent dans votre système. Sans dépendance ni environnement de développement à installer : WebFront n’utilise ni Node.js ni npm.

[English](../README.md) · [Français](README.fr.md) · [简体中文](README.zh-CN.md)

[En images](#en-images) · [Performances](#rapide-mesures-à-lappui) · [Qui l’utilise](#ils-utilisent-webfront) · [Fonctionnement](#comment-ça-marche) · [Construire avec un agent](#décrivez-linterface-votre-agent-la-construit) · [Hello World](#hello-world) · [Plateformes](#plateformes-et-déploiement) · [Site et livre](https://webfront.fr/fr/)

<a href="https://github.com/ambroise-leclerc/ScanForge"><img src="https://raw.githubusercontent.com/ambroise-leclerc/ScanForge/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/media/hero.webp" width="100%" alt="ScanForge, une application WebFront : une galerie de cartes flotte sur une galaxie de points, le Mont-Saint-Michel s'assemble à partir de son nuage de points, puis ses couleurs changent en une onde partie du centre"></a>

<sub><a href="https://github.com/ambroise-leclerc/ScanForge">ScanForge</a>, une application WebFront, enregistrée par le programme lui-même en temps réel. Vulkan dessine le relevé de 226 millions de points ; les cartes, le dock et les panneaux sont une page React. Données : LiDAR HD et orthophotos de l’IGN.</sub>

[![CI](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml/badge.svg?branch=develop)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Windows · MSVC](https://img.shields.io/badge/CI-Windows%20%C2%B7%20MSVC-0078D4)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![macOS · Apple Clang](https://img.shields.io/badge/CI-macOS%20%C2%B7%20Apple%20Clang-555555)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Linux · GCC](https://img.shields.io/badge/CI-Linux%20%C2%B7%20GCC-E95420)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Linux · aarch64](https://img.shields.io/badge/CI-Linux%20%C2%B7%20aarch64%20%C2%B7%20GCC%2013-E95420)](https://github.com/BareNative/WebFront/actions/workflows/BuildAndTest.yml)
[![Jetson Orin](https://img.shields.io/badge/CI-Jetson%20Orin-76B900)](JETSON.md)
[![Android · API 28+](https://img.shields.io/badge/CI-Android%20%C2%B7%20API%2028%2B%20%C2%B7%20emulator-3DDC84)](ANDROID.md)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C)](../CMakeLists.txt)
[![Header-only](https://img.shields.io/badge/library-header--only-2EA043)](../include/)

</div>

## En images

<table>
<tr>
<td width="50%"><img src="https://raw.githubusercontent.com/ambroise-leclerc/ScanForge/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/media/glass.webp" width="100%" alt="Le dock grossit sous le pointeur et les panneaux changent de forme au-dessus de la tour Eiffel"><br><b>Des panneaux transparents, un verre natif.</b> Le dock et les panneaux sont du HTML animé avec React et Motion. La page envoie leur contour au moteur, et une passe Vulkan courbe et floute la scène derrière eux.</td>
<td width="50%"><img src="https://raw.githubusercontent.com/ambroise-leclerc/ScanForge/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/media/reveal.webp" width="100%" alt="Le nuage de points de San Francisco s'assemble depuis son centre"><br><b>13 milliards de points, lus à la demande.</b> La vue décide quelles parties de San Francisco lire. La page ne reçoit jamais un point : elle envoie des commandes et affiche la télémétrie. Données : USGS 3DEP.</td>
</tr>
</table>

Pendant que la vue de San Francisco tourne, ScanForge dessine **25 millions de points en 9,5 ms de temps GPU par image, à 60 images par seconde**, dans une fenêtre de 1600 × 1000. C'est [sa propre mesure](https://github.com/ambroise-leclerc/ScanForge/blob/a9a24572e0d7f0bb7fb6b8b28b2f3a164f04b496/docs/README.fr.md#comment-ça-marche), sous Linux avec une Radeon AI PRO R9700 et un écran virtuel à 60 Hz : 60 est donc le plafond. Les mesures de WebFront couvrent Windows, macOS et Linux.

## Rapide, mesures à l'appui

Votre moteur écrit dans une surface de la fenêtre, pas dans une page web : aucune image n'est encodée, copiée dans JavaScript ni envoyée par le pont.

| | Mesure | Où |
| --- | --- | --- |
| **120 images par seconde sur un GPU intégré** | 119,9 à 120,1 affichées, pour 0,8 ms de temps GPU chacune, avec l'interface à côté de la scène, par-dessus, ou absente | Intel Iris Plus 655, Windows 11, écran à 120 Hz |
| **Une page occupée n'arrête pas la scène** | JavaScript bloqué pendant une seconde : 60 images sur 60 ont atteint l'affichage, 120 sur 120 à 120 Hz (sous Windows, le bureau composé) | Apple M2 à 60 Hz ; Windows 11 aux deux cadences |
| **Le processeur reste à vous** | 1 à 3 % d'un cœur pour l'application à 60 images par seconde, 6 à 19 % à 120 | Windows 11 : RTX 4060 Ti à 60 Hz, Intel Iris Plus 655 à 120 Hz |
| **Un appel de la page vers le C++, aller et retour** | 0,14 ms, en médiane | WebKitGTK, Ryzen 9 3900X, machine chargée |
| **Une page embarquée s'affiche aussitôt** | 24 ms entre le début de sa navigation et son premier affichage, pour une page vide ; ce que la vôtre dessine s'y ajoute | WebKitGTK, même processeur, machine au repos |
| **Un petit exécutable** | 1,5 Mo, interface comprise, pour la plus petite fenêtre ; le moteur web est celui du système | Linux x86-64 |

Ces chiffres sont ceux des machines nommées, avec la scène légère de l'[exemple](NATIVE_RENDERING_EXAMPLE.md) : une scène plus lourde coûte ce que votre moteur lui fait coûter. Les conditions, les autres systèmes et ce qui n'a pas été atteint sont dans le [rendu GPU natif](#rendu-gpu-natif), la [matrice](NATIVE_RENDERING_MATRIX.md), la [mesure du pont](BUILD_TIME_STUDY.md#a-lower-optimization-level-for-the-application-unit-1228) et l'étude du [démarrage et de la mémoire](PERFORMANCE.md), qui dit aussi ce que prend le moteur web du système : environ 195 Mio pour une fenêtre vide sous Linux.

## Ils utilisent WebFront

<table>
<tr>
<td width="50%"><a href="https://github.com/UnusMundusWave/Halo"><img src="https://raw.githubusercontent.com/UnusMundusWave/Halo/443a473090a344365953df6ff08ade560bd2deb3/docs/images/galaxy.webp" width="100%" alt="Halo : les mots d’une réponse s’allument dans une galaxie de 4 864 mots, reliés au texte par des fils"></a><br><b><a href="https://github.com/UnusMundusWave/Halo">Halo</a>.</b> Un modèle de langage de 95 milliards de paramètres, vu de l’intérieur pendant qu’il répond. Le moteur C++ et Vulkan porte les sondes ; la page dessine en direct ce qu’elles lisent.</td>
<td width="50%"><a href="https://github.com/james-smith-not-an-ia/fractal-explorer"><img src="https://raw.githubusercontent.com/james-smith-not-an-ia/fractal-explorer/929f7c5d0fd53413231a7bba34bd112a7983d3ba/docs/images/mandelbulb.jpg" width="100%" alt="FractalExplorer : le Mandelbulb sous des panneaux translucides"></a><br><b><a href="https://github.com/james-smith-not-an-ia/fractal-explorer">FractalExplorer</a>.</b> Douze fractales en deux et trois dimensions, calculées par Vulkan pendant que vous vous déplacez, sous des panneaux de verre.</td>
</tr>
<tr>
<td width="50%"><a href="https://github.com/camille-martin-paris/ImpactSim"><img src="https://raw.githubusercontent.com/camille-martin-paris/ImpactSim/8a90b05e80a681af211fa8c4f6691a72b5857a8f/docs/interface.fr.gif" width="100%" alt="ImpactSim : une berline contre un SUV, rejoué dans plusieurs vues"></a><br><b><a href="https://github.com/camille-martin-paris/ImpactSim">ImpactSim</a>.</b> Un simulateur de choc automobile pour l’enseignement : quatre solveurs, des mannequins articulés, un rendu Vulkan.</td>
<td width="50%"><a href="https://github.com/ambroise-leclerc/VoxelKit"><img src="https://raw.githubusercontent.com/ambroise-leclerc/VoxelKit/689b22cf3cc8c9a0221ec32aa98d4d557aafba86/docs/images/vortex.jpg" width="100%" alt="VoxelKit : un volume dans l’espace et ses trois coupes liées"></a><br><b><a href="https://github.com/ambroise-leclerc/VoxelKit">VoxelKit</a>.</b> Des volumes médicaux et scientifiques au fil du temps, coupés dans toutes les directions, annotés et mesurés.</td>
</tr>
<tr>
<td width="50%"><a href="https://github.com/james-smith-not-an-ia/BeamFormers"><img src="https://raw.githubusercontent.com/james-smith-not-an-ia/BeamFormers/6af5b2834dfb1522f4570e90eeb70700a539fdfc/docs/images/matrix.jpg" width="100%" alt="BeamFormers : une matrice de 144 éléments forme un volume"></a><br><b><a href="https://github.com/james-smith-not-an-ia/BeamFormers">BeamFormers</a>.</b> Comment des réseaux de transducteurs à ultrasons forment des images, simulé sur le GPU pendant que vous réglez les paramètres.</td>
<td width="50%"><a href="https://github.com/ambroise-leclerc/SiliconForge"><img src="https://raw.githubusercontent.com/ambroise-leclerc/SiliconForge/9179e443ca332bf3fd31fd7af443ab651187da76/docs/images/counter.png" width="100%" alt="SiliconForge : un compteur sur une platine d’essai, ses signaux et les registres du processeur"></a><br><b><a href="https://github.com/ambroise-leclerc/SiliconForge">SiliconForge</a>.</b> Un émulateur de microcontrôleur : un cœur exact au cycle près, une platine d’essai, un analyseur logique et un moniteur série.</td>
</tr>
</table>

<sub>Images issues des projets eux-mêmes, sous leurs propres licences ; chacune mène à son dépôt.</sub>

Et aussi [ScanForge](https://github.com/ambroise-leclerc/ScanForge) ci-dessus, [LocalMind](https://github.com/BareNative/LocalMind) (de grands modèles de langage sur votre machine), [Partition](https://github.com/ambroise-leclerc/Partition) (apprendre le piano avec une partition qui vous suit) et [WorldBolt](https://github.com/ambroise-leclerc/WorldBolt) (un atelier de recherche sur les modèles du monde). La [liste des projets publics](WEBFRONT_USERS.md) donne le fichier de construction et la version de chacun. Le vôtre y est le bienvenu.

## Comment ça marche

```mermaid
flowchart LR
    subgraph window ["Une fenêtre native"]
        P["Page : TypeScript, React, transparente"]
        S["Surface prêtée par WebFront"]
    end
    E["Votre moteur : Vulkan ou Metal, son propre thread"]
    E -- "images, jamais par le pont" --> S
    P -- "commandes typées" --> E
    E -- "télémétrie typée" --> P
```

- **Natif là où cela compte.** Le moteur garde son GPU, son thread et sa cadence. Aucune image n'est encodée ni envoyée à la page, et une page bloquée pendant une seconde n'a pas arrêté la scène placée à côté dans nos [essais sous Windows et macOS](NATIVE_RENDERING_MATRIX.md).
- **Moderne là où cela se voit.** Transparence et animations CSS, React, Motion, polices web : `wf` installe les paquets qui fonctionnent dans un navigateur et verrouille leurs versions.
- **Header-only.** Incluez `<webfront/WebFront.hpp>`, liez `WebFront::WebFront` et embarquez l'interface terminée dans votre exécutable.

**Où la page peut recouvrir la scène :** sous Windows et Linux, après un [contrôle](NATIVE_RENDERING_MATRIX.md) que l'application effectue sur l'écran utilisé. Sous macOS, WebFront place la page à côté de la scène, car l'API publique garde la vue web opaque. Sans moteur GPU, la même interface fonctionne sur toutes les [plateformes prises en charge](#plateformes-et-déploiement), dans une fenêtre native ou un navigateur.

## Décrivez l'interface, votre agent la construit

Les agents de programmation connaissent déjà TypeScript, CSS et React. WebFront leur donne le reste du cycle via MCP : créer, prévisualiser dans la fenêtre de votre application, vérifier les types par rapport à vos fonctions C++, tester et embarquer. Une demande peut être aussi courte que celle-ci :

```text
Ajoute en bas de la fenêtre un dock flottant qui grossit sous le pointeur, et un panneau
translucide qui glisse pour choisir la palette et la taille des points. Utilise React et Motion,
appelle la fonction C++ « viewer.set », garde le reste de la page transparent, puis vérifie,
teste et affiche l'aperçu.
```

Vous changez une phrase et voyez le résultat dans l'aperçu ; les fonctions C++ et le moteur restent les vôtres. Toute la page de ScanForge (galerie, dock, panneaux, anglais et français) tient en **1 077 lignes** de TypeScript et de CSS. [Configurer votre agent →](#développer-avec-un-agent)

## De la première fenêtre à l'exécutable

WebFront est un framework d’interface utilisateur C++ qui produit des interfaces modernes et réactives. C’est une bibliothèque C++23 distribuée sous forme d’en-têtes : la logique de votre application reste en C++, l’interface se construit avec TypeScript, React et les paquets compatibles avec les navigateurs, et l’application terminée se distribue dans un seul exécutable.

Avec `app.bootstrap("developer")`, l’application ouvre son propre environnement de développement. Dans cette fenêtre, `wf` compile l’interface, affiche un aperçu, vérifie les types et lance les tests Jasmine. Vous pouvez utiliser le terminal ou confier les mêmes opérations à un agent de programmation via MCP. Il n’y a ni dépendance ni environnement de développement à installer. WebFront compile, verrouille les versions et intègre dans l’exécutable de l’application les frameworks d’interface TypeScript comme React, Preact, Solid ou Lit, sans recourir à Node.js ni à npm.

Une fois l’interface prête, embarquez ses ressources dans l’exécutable. Vous obtenez une application compacte et autonome qui fonctionne hors ligne, dans une fenêtre native ou, sur les systèmes embarqués et sans écran, via un navigateur web.

<a href="#jeu-de-la-vie--du-calcul-c-à-lapplication-native"><img src="images/life-bootstrap.gif" width="100%" alt="Parcours du jeu de la vie : application C++, terminal wf, installation des dépendances et aperçu React"></a>

L'animation présente le programme C++ et l'interface ; les temps d'attente sont condensés et l'aperçu agrandi pour la lisibilité. Le [parcours ci-dessous](#jeu-de-la-vie--du-calcul-c-à-lapplication-native) utilise les sources compilées du dépôt.

## Ce que vous obtenez

- **Développez avec un agent.** Via MCP, il peut créer l’interface, installer les paquets, afficher un aperçu, lancer les tests et embarquer les ressources. Selon les droits que vous lui accordez, il peut aussi inspecter l’application en cours d’exécution, interagir avec son interface et appeler les fonctions C++ de votre choix. [Développer avec un agent →](#développer-avec-un-agent) · [Automatisation →](#laisser-un-agent-piloter-votre-application)
- **Voyez votre état C++ en direct.** Dans l’environnement de développement, des inspecteurs montrent les fonctions C++ enregistrées et leurs appels, les navigateurs connectés, les paquets verrouillés, la passerelle et les objets que vous déclarez avec `app.watch`, rafraîchis pendant que l’interface tourne. [Essayer avec le jeu de la vie →](#5-essayer-le-résultat) · [Watches →](WATCHES.md)
- **Retrouvez les mêmes dépendances sur chaque poste.** La version de l’environnement de développement est épinglée. Son intégrité est vérifiée par SHA-512 et il est mis en cache au premier lancement. Le manifeste et le fichier de verrouillage fixent les dépendances pour toute l’équipe et ses agents. [Environnement de développement →](DEVELOPER_ENVIRONMENT.md)
- **Ajoutez une interface à un logiciel C++ existant.** Gardez la maîtrise de votre boucle d’événements, de vos threads de travail, de vos appareils et de vos calculs SIMD ou CUDA. Ouvrez une fenêtre native ou utilisez le navigateur du système, et faites tourner plusieurs applications ou fenêtres côte à côte. [Intégration à l’application hôte →](HOST_INTEGRATION.md)
- **Affichez à la vitesse native du GPU.** Présentez votre propre scène Vulkan ou Metal dans la fenêtre de l’application, avec l’interface web à côté ou, là où la plateforme le permet, par-dessus. Aucun pixel ne transite par le pont, et votre moteur garde son thread et sa cadence même quand la page est occupée. [Résultats mesurés →](#rendu-gpu-natif) · [Rendu natif →](NATIVE_RENDERING.md)
- **Transférez directement des données typées.** Tableaux numériques, bitsets compactés, conteneurs standard et structures que vous décrivez transitent par une passerelle WebSocket binaire, sans conversion en JSON ou en base64. C++ peut diffuser des flux de valeurs vers la page, les appels peuvent être annulés ou limités dans le temps, et `wf check` vérifie la page contre vos fonctions C++. [Types du pont →](BRIDGE_TYPES.md) · [Modèle d’exécution →](ASYNC_EXECUTION.md)
- **Testez et distribuez.** Le lanceur de tests dans le navigateur, les contrôles d’accessibilité et le framework public `webfront::bdd` complètent votre projet CMake. Embarquez l’interface finale, produisez un installateur avec sa nomenclature logicielle et remplacez les exécutables par des mises à jour signées. [Tests →](#tester-votre-application) · [Accessibilité →](ACCESSIBILITY.md) · [Distribution →](DISTRIBUTION.md)
- **Choisissez vos technologies d’interface.** Utilisez TypeScript, React et des paquets compatibles avec les navigateurs, ou créez des îlots DOM directement en C++. Des composants optionnels permettent de générer des formulaires et des inspecteurs à partir de descripteurs de types C++. [DOM →](DOM.md) · [React →](REACT.md) · [Formulaires →](FORMS.md)

**Site et livre : [webfront.fr](https://webfront.fr/fr/)** · [Le livre WebFront](https://webfront.fr/fr/book/) · [Documentation](./) · [Historique des versions](CHANGELOG.md)

## Plateformes et déploiement

> **Commencez par la fenêtre native et le moteur web du système** : WebKitGTK sous Linux, WKWebView sous macOS, WebView2 sous Windows. Aucun navigateur n'est téléchargé ni livré avec l'application. **CEF est un dernier recours** : ne l'activez que si un besoin vérifié exclut le moteur du système, et écrivez lequel. Un paquet système manquant n'en est pas un : installez-le.

| Cible | Interfaces possibles | Périmètre de validation |
| --- | --- | --- |
| Windows | WebView2 natif, navigateur système ; CEF (dernier recours) | CI desktop avec MSVC ; WebView2 nécessite le runtime Evergreen |
| macOS 13.3+ pour la fenêtre native | WKWebView système, navigateur système ; CEF (dernier recours) | CI desktop avec AppleClang |
| Linux | WebKitGTK 6.0 natif, navigateur système ; CEF (dernier recours) | CI desktop avec GCC ; couverture Clang étendue |
| iPhone et iPad (iOS 16.4+) | WKWebView système sous UIKit, sans socket | **Simulateur seulement** (CI `ios-simulator`, niveau S3) ; aucun appareil qualifié ; voir le [guide iOS](IOS.md) |
| Android (API 28+) | WebView système dans une `Activity`, sans socket ni permission ; AAR de l'hôte et des en-têtes | **Émulateur en CI** (`android-emulator`, `android-direct-view`, `android-life`, niveau S3) et **une tablette qualifiée à la main** (Android 13, arm64) ; aucun autre appareil ; voir [Android](#android) |
| Linux ARM64 / NVIDIA Jetson | WebKitGTK selon disponibilité, navigateur système ; CEF (dernier recours) | CI ARM64 avec GCC 13 et validation sur **Orin Nano Super 8 Go** ; voir le [guide Jetson](JETSON.md) |

Conçu pour suivre le C++ standard sur les différentes plateformes, le cœur utilise ses mécanismes et un fournisseur réseau remplaçable. Le chemin navigateur système évite de lier un toolkit graphique ou un moteur de fenêtre web natif. La cible doit fournir un **compilateur et une bibliothèque standard C++23 adaptés, le réseau et les threads du système, ainsi qu'un navigateur**. GCC 13 est le minimum avec support au mieux ; la [politique de support](adr/ADR-022-profils-et-niveaux-de-support.md) précise les chaînes testées et leurs engagements.

**Sans dépendance. Aucun runtime WebFront séparé.** Le cœur suit le modèle du réseau et de l'exécution du C++ standard. En attendant la standardisation et la disponibilité de ces mécanismes dans les bibliothèques standard, CMake fournit des implémentations externes épinglées : la couche réseau `stdnet` maintenue pour cette transition et, si nécessaire, `stdexec` pour les senders. Elles assurent l'intérim à la compilation ; aucun binaire de bibliothèque WebFront n'est à installer. Les fenêtres natives conservent les prérequis de leur plateforme. L'environnement de développement met ses outils et paquets vérifiés en cache au premier usage ; la version de production embarquée n'a besoin ni de ce cache ni des sources de l'interface.

### Android

WebFront s'exécute dans la WebView système d'une `Activity`, sans socket en écoute et sans permission `INTERNET` : les ressources de la page viennent du
serveur de votre application par une connexion qui ne traverse aucun réseau, et le pont passe par un seul port de messages de la WebView (messages
ArrayBuffer là où la WebView les porte, chaînes ailleurs). Votre C++ est compilé par votre propre construction NDK avec les en-têtes ; le seul code
qui ne peut pas être un en-tête est un petit hôte Java, livré dans un **AAR** qui porte aussi les en-têtes sous forme de paquet Prefab sans binaire
(aucune bibliothèque compilée, aucune permission).

**Niveau de support.** Android est optionnel et **n'est pas encore un niveau supporté**. La CI le construit avec le NDK r30 (plancher API 28) et l'exécute sur un
émulateur API 35 : les scénarios unitaires, puis une application réelle (ressources, pont, cycle de vie, boîtes de dialogue, sélecteur de fichiers, téléchargements,
retour, clavier), Hello World et le jeu de la vie, construits depuis l'AAR seul. Une tablette (CUBOT Tab S9, Android 13, arm64-v8a, WebView 159) a été qualifiée à la
main. Aucun autre appareil ne l'a été, et le temps que le système accorde avant de suspendre votre processus n'a pas été observé. Une page par application ; le MCP de
l'application et le mode code ne sont pas proposés ; la suite Jasmine partagée ne s'exécute pas sur la vue directe. [PROJECT_STATUS.md](PROJECT_STATUS.md) donne le périmètre exact.

**Essayer.** Depuis un dépôt cloné, avec le SDK Android, le NDK r30, JDK 17, Gradle 9, CMake 4 et un émulateur ou un appareil sur `adb` :

```bash
test/mobile/RunAndroidExamples.sh                       # construit l'AAR et Hello World, l'exécute, vérifie le pont
WEBFRONT_EXAMPLES_VARIANT=release test/mobile/RunAndroidExamples.sh   # les constructions de production, qui doivent démarrer
```

**Dans votre application**, ajoutez l'AAR et activez Prefab, puis liez les en-têtes depuis votre projet CMake :

```kotlin
android { buildFeatures { prefab = true } }
dependencies { implementation("org.webfront:webfront:<version>") }
```

Le [guide Android](ANDROID.md) part d'une machine vierge et construit Hello World et le jeu de la vie ; la [distribution](DISTRIBUTION.md) dit comment l'AAR est fabriqué et
consommé. Une construction de production du jeu de la vie, avec son interface React embarquée, pèse environ 3,2 Mo pour arm64. L'AAR n'est sur aucun registre public : Maven Central est prévu quand le projet sera stable.

### CUDA et applications embarquées

**Gardez CUDA dans votre application C++, y compris sur NVIDIA Jetson Orin Nano.** WebFront n'impose pas le moteur de calcul : votre boucle hôte ou vos workers exécutent le code CPU ou CUDA, tandis que l'interface modifie les paramètres et affiche les résultats par tableaux typés. Isolez les unités `.cu` des en-têtes C++23 de WebFront lorsque le compilateur CUDA l'exige. Aucun toolkit CUDA n'est nécessaire aux applications qui ne l'utilisent pas.

**L'[exemple Boing Ball fourni](HOST_LOOP_EXAMPLE.md) fonctionne sur CPU ou CUDA.** Une balle à damier rebondit au-dessus d'un sol réfléchissant ; passez au verre teinté pour découvrir réflexion, réfraction et faisceaux de lumière colorée. Chaque pixel est calculé par l'hôte C++, tandis que la page affiche sur un canvas ce qu'elle reçoit : des pixels dans un tableau typé, ou [de la vidéo ou du JPEG](VIDEO.md) quand la machine sait les encoder. La même boucle hôte fonctionne avec une fenêtre native ou le navigateur système.

![Animation CUDA de la Boing Ball dans une fenêtre native sur Jetson Orin Nano : balle à damier, puis verre illuminé](images/host-loop-boing.gif)

```bash
cmake --build build --target WebFrontHostLoop --parallel 2
build/examples/WebFrontHostLoop --quality 0
# Avec un moteur CUDA compilé et un GPU disponible :
build/examples/WebFrontHostLoop --engine cuda --glass --stats
```

Avec un générateur multi-configuration comme Visual Studio, remplacez `build/examples/` dans les commandes ci-dessus par `build/examples/Debug/`, ou `build/examples/Release/` après une construction avec `--config Release`. L’exécutable se nomme `WebFrontHostLoop.exe`.

Ces commandes partent de la racine du dépôt, après configuration. CUDA est détecté automatiquement ; `-DWEBFRONT_HOST_LOOP_CUDA=OFF` construit l'exemple CPU complet sans toolkit. Ajoutez `--browser` pour choisir le navigateur système. Le [guide de l'exemple](HOST_LOOP_EXAMPLE.md) décrit qualité, benchmark et configuration du compilateur CUDA séparé.

**Qualifié sur Jetson Orin Nano Super 8 Go :** constructions sur carte réelle, rendu CPU/CUDA, tests de fenêtre native et du pont, vérifications d'une distribution avec sandbox. Un [workflow de validation matérielle](JETSON_RUNNER.md) de confiance complète la CI ARM64 hébergée. La [qualification de la carte](JETSON.md) et les [mesures de rendu](HOST_LOOP_EXAMPLE.md) précisent la pile testée et le périmètre. NX/AGX et les autres versions JetPack demandent leur propre qualification ; ces résultats n'établissent pas l'accélération du rendu à l'intérieur du sandbox WebKit.

Sous Linux, WebKitGTK utilise par défaut le mode développement, avec son sandbox désactivé. Pour distribuer, sélectionnez `-DWEBFRONT_DISTRIBUTION=ON` et incluez le profil de sandbox de l'application lorsque nécessaire. [Développement et distribution →](WEBKITGTK.md#development-and-distribution)

## Rendu GPU natif

**Votre moteur dessine directement dans une surface native, et la page web le pilote.** Nouveau dans la version 1.6 : WebFront prête à votre moteur une surface de la fenêtre de l’application. Le moteur garde son GPU, son thread et sa cadence ; l’interface envoie des commandes et reçoit la télémétrie par le pont. Aucune image n’est encodée ni envoyée à la page.

L’[exemple fourni](NATIVE_RENDERING_EXAMPLE.md) calcule la Boing Ball par lancer de rayons dans un compute shader. Mesures sur des écrans physiques à 60 Hz, avec l’interface dans un panneau à côté de la scène :

| Système | Scène | Intervalle affiché, p50 / p99 | Temps GPU par image, p50 |
| --- | --- | ---: | ---: |
| Windows 11, RTX 4060 Ti, Vulkan | 1100 × 640 | 16,7 / 19,6–20,5 ms | **0,5 ms** |
| macOS 27, Apple M2, Metal | 1480 × 1280 | 16,67 / 16,67 ms | **1,4 ms** |
| Linux (Wayland), Radeon AI PRO R9700, Vulkan | 2560 × 1440 | 16,67 / 16,67–50,00 ms | non mesuré |

- **C’est l’écran qui fixe la cadence.** Les essais sous Windows et macOS ont affiché 59,8 à 59,9 images par seconde ; sous Linux, le moteur en a produit 60 par seconde, sur une machine chargée par d’autres travaux. Une image dure 16,67 ms à 60 Hz : les temps GPU ci-dessus en laissent l’essentiel à votre scène.
- **Une page occupée n’arrête pas la scène.** Avec le JavaScript de la page bloqué pendant une seconde, 60 images ont tout de même atteint l’écran sous macOS et le bureau composé sous Windows.
- **Peu de CPU.** Sous Windows, le processus a utilisé 1 à 3 % d’un cœur avec le moteur GPU.

Ces observations portent sur une machine par système, à la charge légère de l’exemple (une passe sous Windows et macOS, deux sous Linux) ; une scène plus lourde coûte davantage. Entre un changement de caméra posté en C++ et son affichage, la médiane était de 56 à 67 ms sous macOS et de 76 à 91 ms sous Windows. Aucun essai n’a utilisé d’écran au-delà de 60 Hz : aucune cadence d’affichage supérieure n’est donc annoncée. La [matrice](NATIVE_RENDERING_MATRIX.md) donne les conditions et ce qui est refusé ou non testé.

**Choisissez comment la page rencontre la scène.** Commencez par la fenêtre native et le moteur web du système, par-dessus la scène ou à côté :

| Disposition | Windows | macOS | Linux |
| --- | --- | --- | --- |
| Page à côté de la scène | [Win32 + WebView2](NATIVE_RENDERING_WINDOWS.md) | [AppKit + WKWebView](NATIVE_RENDERING_MACOS.md) | [GTK 4 + WebKitGTK](NATIVE_RENDERING_LINUX.md) |
| Page par-dessus la scène | Après une [vérification mesurée](NATIVE_RENDERING_WINDOWS_OVERLAY.md) à l’exécution | [Refusée](NATIVE_RENDERING_MACOS_OVERLAY.md) : l’API publique garde la vue opaque | Après une [vérification mesurée](NATIVE_RENDERING_LINUX.md#overlay-the-page-over-the-scene) à l’exécution |

Par-dessus une scène, la page peut publier les [régions](NATIVE_RENDERING.md#input-routing) qui reçoivent les entrées, la scène reçoit le reste ; les écrans tactiles et les stylets ne sont pas encore qualifiés.

**Dernier recours : la page en [texture dans l’image de votre moteur](INTERFACE_TEXTURE.md).** Elle exige CEF, soit 300 à 900 Mo à télécharger puis à livrer avec l’application, et ne fonctionne que sous Linux : images GPU partagées sous Wayland (AMD), ou pixels envoyés par le CPU. Ne la prenez que pour [ce qu’une vue du système ne sait pas faire](INTERFACE_TEXTURE.md#before-you-choose-cef), comme une interface placée dans la scène 3D. Une interface immobile n’y coûte aucune nouvelle copie : aucune sur 600 images avec les images GPU partagées.

Pour lancer l’exemple, depuis la racine du dépôt :

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DWEBFRONT_ENABLE_NATIVE_RENDERING=ON
cmake --build build --config Release --target WebFrontNativeRendering --parallel 2
build/examples/WebFrontNativeRendering --window --seconds 0
```

Il demande le [moteur de fenêtre native](#2-ajouter-la-fenêtre-et-les-outils) de la plateforme et, sous Windows et Linux, les prérequis Vulkan des guides ci-dessus. Avec Visual Studio, l’exécutable est dans `build/examples/Release/`.

## Des mécanismes conçus pour les performances

Conservez les calculs lourds dans le code natif et transmettez les données utiles à l'interface : les buffers numériques restent typés, les bitsets empaquetés et les appels asynchrones. Le serveur possède son thread ; votre boucle de calcul et vos workers restent indépendants. L'adaptateur React optionnel regroupe les mises à jour des instantanés C++ par navigateur, et l'API DOM regroupe les écritures.

Ces mécanismes permettent de maîtriser sérialisation, fréquence des mises à jour et coût de l'interface. Les performances complètes dépendent aussi de la taille des messages, du rendu et du matériel. Mesurez séparément calcul, transport et affichage ; le [guide d'exécution](ASYNC_EXECUTION.md) précise où tourne le travail et comment garder les callbacks réactifs.

Exemple mesuré : la Boing Ball sur **Jetson Orin Nano Super 8 Go** (mode d'alimentation `MAXN_SUPER`) affiche dans sa fenêtre native :

| Scène | Fenêtre | CPU (6 threads) | CUDA |
| --- | --- | ---: | ---: |
| Balle opaque | par défaut | 18–19 images/s | 17–23 images/s |
| Balle opaque | tampons GPU | 19 images/s | 30 images/s |
| Verre et faisceaux lumineux | par défaut | Environ 0,85 image/s | 18 images/s |
| Verre et faisceaux lumineux | tampons GPU | Environ 0,85 image/s | 18 images/s |

Scène de 960 × 720, quatre rayons par pixel ; fenêtre de 800 × 600 pixels CSS sur un bureau X11 dont l'écran se rafraîchit à 30 Hz, plafond de ces chiffres. Construction Release, GCC 13.3, CUDA 13.2.86, L4T R39.2.2, WebKitGTK 2.52.6 en mode développement (sandbox désactivé). La fenêtre lit chaque image dans la [mémoire que l'hôte partage avec elle](WEBKITGTK.md#shared-images), sans encodage. Les [tampons GPU](WEBKITGTK.md#gpu-buffers) sont une option de la fenêtre, désactivée par défaut (`--hardware-buffers` dans l'exemple). Deux passes pour chaque cas, sept pour la balle opaque CUDA dans la fenêtre par défaut, le chiffre le moins stable. Ces observations sont propres à cette carte, sans garantie universelle de débit. Le [rapport de mesure](HOST_LOOP_EXAMPLE.md#measurements-of-2026-12-08) distingue calcul, transport et dessin, en donne les conditions et compare avec les images transportées par le pont.

## Par où commencer ?

- **Travailler avec un agent :** [parcours de développement](#développer-avec-un-agent) et [automation de l'application](#laisser-un-agent-piloter-votre-application).
- **Évaluer la bibliothèque :** [Hello World](#hello-world), puis le [parcours du jeu de la vie](#jeu-de-la-vie--du-calcul-c-à-lapplication-native).
- **Ajouter une interface à un logiciel existant :** [intégration CMake](#intégrer-webfront-dans-votre-projet) et [exemple de boucle hôte](../examples/host-loop/HostLoop.cpp).
- **Afficher une scène GPU :** [rendu natif](#rendu-gpu-natif) et son [exemple](NATIVE_RENDERING_EXAMPLE.md).
- **Préparer la production :** [tests](#tester-votre-application), [contrats et limites](#contrats-et-limites) et [état du support](PROJECT_STATUS.md).

## Développer avec un agent

Une application WebFront est un programme C++ dont l'interface TypeScript/TSX se trouve dans **`ui/`** (`ui/main.ts` ou `ui/main.tsx`). Elle se développe avec **`wf dev`**, dans le terminal ouvert par `app.bootstrap("developer")`. Des pages HTML et JavaScript servies par `documentRoot` restent possibles, mais ne constituent pas ce parcours outillé.

Avec l'environnement épinglé, l'ordre est : `wf create app` (nom du starter, pas du projet ; `store` part d'un store d'état C++), `wf init`, `wf install <paquet>` pour les dépendances navigateur, puis `wf dev ui/main.ts`. Terminez par `wf check`, `wf test` et `wf embed` selon la configuration du projet. `wf create life` fournit le starter React du parcours ci-dessous ; `wf help agents` décrit la marche à suivre.

**L'agent exécute les commandes lui-même**, par MCP, sans demander à l'utilisateur de les saisir. Dans une build de développement, l'application active l'automatisation avec `webfront::automation::enableAutomation(app, {.grants = {...}})` ; les autorisations restent choisies par son propriétaire. L'application devient alors le serveur MCP : aucun autre programme n'est construit ni lancé. Elle affiche son URL et le chemin d'une configuration cliente privée (`mcp.json`, avec l'URL et un jeton Bearer, hors du projet) :

```text
WebFront MCP (grants: check, build, preview): http://127.0.0.1:PORT/mcp - client configuration: .../sessions/SESSION/mcp.json
```

```json
{"mcpServers": {"webfront": {"type": "http", "url": "http://127.0.0.1:PORT/mcp", "headers": {"Authorization": "Bearer TOKEN"}}}}
```

Donnez ce fichier au client MCP (`claude --mcp-config PATH/mcp.json`) et ne copiez jamais le jeton dans le projet. L'agent appelle ensuite `webfront.start` avec `create`, `preview` (après chaque modification, à la place de `wf dev`), `check`, `test` ou `embed`, et suit chaque exécution avec `webfront.result`.

Dans un projet consommateur, `webfront_write_agent_guide()` écrit un `AGENTS.md` à la racine ; `wf create` le place à côté des sources du starter. Le [guide des agents](DEVELOPING_WITH_AGENTS.md) détaille ce contrat.

## Du C++ à une interface réactive

Enregistrez votre calcul, ouvrez les outils, puis construisez l'interface dans le terminal de l'application. `life-project` désigne le répertoire de travail de l'interface.

## Hello World

Le programme minimal [HelloWorld.cpp](../examples/hello-world/HelloWorld.cpp) sert la page embarquée et l'ouvre dans le navigateur système. `webfront::WebFront` sélectionne toujours ce navigateur.

```cpp
#include <webfront/WebFront.hpp>

int main() {
    webfront::WebFront app;
    app.show();
}
```

```bash
mkdir build
cd build
cmake ..
cmake --build .
examples/HelloWorld
```

Avec Visual Studio, lancez `examples\Debug\HelloWorld.exe` ; `--config Release` sélectionne `examples\Release\`. Appuyez sur Entrée dans le terminal pour arrêter le serveur.

L'[API DOM](DOM.md) permet aussi de construire la page en C++, sans fichiers d'interface :

```cpp
#include <webfront/WebFront.hpp>

int main() {
    webfront::WebFront app;
    app.onUIStarted([](auto ui) {
        auto doc = ui.document();
        auto root = doc.island();
        auto button = doc.element("button");
        auto label = doc.text("Cliquez ici");
        button.append(label);
        button.listen("click", [label](std::string) { label.setText("Cliqué"); });
        root.append(button);
    });
    app.show();
}
```

## Jeu de la vie : du calcul C++ à l'application native

L'exemple part d'une simulation C++, ajoute une interface React puis l'embarque dans l'exécutable. Prérequis : Git, CMake **3.31+** et un compilateur C++23 (GCC **13+**, avec support S2 au mieux pour GCC 13). Voir les [outils des distributions LTS](#outils-de-construction-sur-les-distributions-lts) et la [politique compilateur](adr/ADR-022-profils-et-niveaux-de-support.md).

La première configuration CMake, le premier bootstrap et les premières installations de paquets nécessitent Internet. Les ressources téléchargées sont ensuite mises en cache et vérifiables hors ligne.

```bash
git clone https://github.com/BareNative/WebFront.git
cd WebFront
mkdir build
cd build
cmake ..
cmake --build .
```

Aucune option n'est nécessaire. Les commandes suivantes partent de ce répertoire `build`. Avec Visual Studio, les exécutables sont dans `examples\Debug\`, ou `examples\Release\` avec `--config Release`.

### 1. Partir du calcul C++

[Life.hpp](../examples/life/Life.hpp) applique les règles B3/S23 de Conway sur une grille torique de 32 × 32 cellules. Chaque génération produit un `std::bitset<1024>`. [LifeConsole.cpp](../examples/life/LifeConsole.cpp) l'exécute sans interface :

```bash
examples/WebFrontLifeConsole
```

Avec Visual Studio, lancez `examples\Debug\WebFrontLifeConsole.exe`, ou `examples\Release\WebFrontLifeConsole.exe` après une construction avec `--config Release`.

### 2. Ajouter la fenêtre et les outils

L'ajout essentiel de [LifeDeveloper.cpp](../examples/life/LifeDeveloper.cpp) est :

```cpp
#include "LifeFrontend.hpp"

webfront::demo::LifeApp app{"life-project"};
app.cppFunction("life.step", &webfront::demo::nextLife);
app.bootstrap("developer");
app.show();
```

Lancez l'application :

```bash
examples/WebFrontLifeDeveloper
```

Avec Visual Studio, lancez `examples\Debug\WebFrontLifeDeveloper.exe`, ou `examples\Release\WebFrontLifeDeveloper.exe` après une construction avec `--config Release`.

L'exemple crée `life-project` dans le répertoire courant s'il manque et réutilise un projet existant sans écraser ses fichiers. `bootstrap("developer")` charge la version épinglée de l'environnement, vérifie son SHA-512 et la met en cache. Le terminal fournit les commandes `wf`, ainsi que `ls`, `cat`, `tree` et `mounts`, sans exposer de shell système.

**Fenêtre native détectée automatiquement :**

| Plateforme | Moteur | Condition |
| --- | --- | --- |
| Windows | WebView2 Evergreen | Compilateur compatible MSVC ; SDK téléchargé et runtime Evergreen vérifié au démarrage |
| macOS 13.3+ | Cocoa / WebKit système | Clang et cible de déploiement d'au moins 13.3 |
| Linux | WebKitGTK 6.0 | Détection par `pkg-config webkitgtk-6.0` ; [installation](WEBKITGTK.md) |

Si le moteur manque, CMake indique quoi installer et l'exemple ouvre le navigateur système. Installez le prérequis et relancez `cmake ..` pour obtenir la fenêtre native. Ne remplacez pas un moteur manquant par CEF (`-DWEBFRONT_EMBED_CEF=ON`) : c'est un dernier recours pour vos propres applications, qui télécharge et livre Chromium, et les exemples ne le sélectionnent jamais.

La fenêtre native est construite et affichée sur le thread principal ; le serveur possède son thread. Fermer la fenêtre arrête le serveur. Un échec au démarrage renvoie un statut non nul.

**Options avancées :** `-DWEBFRONT_EMBED_WEBVIEW2=ON|OFF`, `-DWEBFRONT_EMBED_WKWEBVIEW=ON|OFF` et `-DWEBFRONT_EMBED_WEBKITGTK=ON|OFF` imposent le choix ; `-DWEBFRONT_AUTODETECT_NATIVE=OFF` désactive la détection. Une valeur explicite est conservée. `cmake .. -UWEBFRONT_EMBED_WKWEBVIEW` rétablit la détection macOS ; adaptez le nom pour les autres moteurs. Les constructions de tests conservent une sélection explicite.

Un autre projet et une autre archive vérifiée peuvent être fournis : `examples/WebFrontLifeDeveloper <project> [<environment-url> <sha512-integrity>]`. Voir la [référence de l'environnement](DEVELOPER_ENVIRONMENT.md).

### 3. Créer l'interface React

Dans le terminal de l'application :

```text
wf create life
wf init
wf install react@19.3.1 react-dom@19.3.1
wf dev ui/main.tsx
```

`wf create life` écrit le [starter TSX et CSS](../examples/life/ui) dans `ui/` sans écraser un répertoire existant. `wf init` crée le manifeste `webfront.project.json`. `wf install` résout et vérifie les paquets, puis verrouille leurs versions dans `webfront-packages.lock.json`, sans lancer de scripts d'installation. `wf restore` reconstruit le cache depuis ce verrou ; `wf restore --offline` le vérifie sans réseau.

`wf dev` compile le TSX avec esbuild-wasm, ouvre l'interface et la reconstruit à chaque sauvegarde. React Fast Refresh et `import.meta.hot` remplacent les modules à chaud, en conservant l'état de la page et sa connexion, et un changement de feuille de style s'applique sans rechargement ; sinon la page est rechargée. Les erreurs apparaissent dans le terminal et l'aperçu, qui conserve sa dernière version valide. Échap ou le bouton Stop du terminal l'arrête ; `wf build` compile une fois. `wf bindings` écrit les déclarations TypeScript de vos fonctions C++ enregistrées, que `wf check` vérifie ensuite.

Éditez `life-project/ui/main.tsx` et `style.css` avec votre éditeur habituel. React dessine la grille ; chaque génération attend C++ :

```js
await webFront.ready;
const step = webFront.cppFunction('life.step');
const next = await step(cells);
```

`cells` et `next` sont des `Uint8Array` de 128 octets correspondant à `std::bitset<1024>`, bit de poids faible en premier dans chaque octet. Tout appel JavaScript vers C++ renvoie une Promise : attendez-la ou traitez son rejet. Les règles du jeu restent en C++.

### 4. Tester et vérifier les types

Installez Jasmine et créez `life-project/tests/life.spec.js` :

```text
wf install jasmine-core@7.0.2
```

```js
describe('la grille Life', () => {
    it('encode 32 fois 32 cellules dans 128 octets', () => {
        const cells = new Uint8Array(32 * 32 / 8);
        for (const i of [330, 331, 332]) cells[i >> 3] |= 1 << (i & 7);
        expect(cells.length).toBe(128);
        expect(cells[41]).toBe(0b00011100);
    });
});
```

Ajoutez ce champ au manifeste (`wf init` ne copie pas cette recette) :

```json
"test": {"specs": ["tests/life.spec.js"]}
```

Puis lancez :

```text
wf test
```

Les specs tournent dans la fenêtre avec la version verrouillée de Jasmine. Un échec renvoie un code non nul.

La compilation TSX retire les types sans les vérifier ; `wf check` utilise le compilateur TypeScript verrouillé par le projet. Créez `life-project/tsconfig.json` :

```json
{
  "compilerOptions": {
    "strict": true,
    "target": "ES2022",
    "module": "ESNext",
    "moduleResolution": "Bundler",
    "jsx": "react-jsx",
    "lib": ["ES2022", "DOM", "DOM.Iterable"],
    "noEmit": true
  },
  "include": ["ui"]
}
```

```text
wf install typescript@5.9.3 @types/react@19.3.0 @types/react-dom@19.3.0
wf check
```

### 5. Essayer le résultat

![Jeu de la vie dans une fenêtre native](images/life-preview.jpg)

Lancez ou suspendez la simulation, avancez d'une génération, dessinez des cellules, changez de motif, de vitesse ou de vue. Les compteurs reflètent le calcul C++. Une seule demande de génération est en cours à la fois ; un échec arrête la lecture et s'affiche dans l'interface.

**Regardez le côté C++ pendant la partie.** Un clic droit sur l'onglet WebFront, puis **C++ state ▸ Watches** : le panneau s'ouvre dans une fenêtre flottante, ou détaché dans une fenêtre native à côté du jeu. Dépliez la watch `grid` : sa valeur, le `std::vector<std::string>` que C++ a calculé en dernier, est rafraîchie pendant la partie et les lignes modifiées sont surlignées. La watch `generations` est modifiable : éditez sa valeur sur place.

<img src="images/life-watches.gif" width="100%" alt="Le jeu de la vie dans sa fenêtre native, pendant que le panneau Watches à côté montre les valeurs des watches grid et generations, rafraîchies à chaque génération, les lignes modifiées surlignées">

[LifeWatches.hpp](../examples/life/LifeWatches.hpp) déclare les deux watches ; WebFront appelle le visiteur, qui prend le verrou de l'application avant de passer l'objet à `visit` :

```cpp
auto gridWatch = app.watch("grid", [&observed](inspect::Visit<const std::vector<std::string>> visit) {
    std::scoped_lock lock{observed.mutex};
    visit(observed.grid);
});
```

Le même menu ouvre **Functions** (chaque `cppFunction` avec sa signature TypeScript, ses appels, échecs et durées), **Browsers and tasks**, **Packages** et **Bridge** (appels en attente, Promises rejetées). Les inspecteurs n'existent que dans l'environnement de développement : dans une build de distribution, `watch` n'enregistre rien. Voir [les inspecteurs](DEVELOPER_ENVIRONMENT.md#the-page-interface-and-floating-terminal) et [Watches](WATCHES.md).

### 6. Embarquer pour distribuer

Déclarez l'entrée et le provider dans le manifeste (`"entries": {"main": "ui/main.tsx"}` et `"providers": {"LifeUI": {"entry": "main", "output": "generated/LifeUI.hpp"}}`), ou passez-les explicitement :

```text
wf embed ui/main.tsx --output generated/LifeUI.hpp
```

La commande compile et rassemble ressources et notices des dépendances dans un en-tête C++ compressé. Fermez la fenêtre de développement, puis reconfigurez le même répertoire `build` :

```bash
cmake .. -DWEBFRONT_LIFE_ASSETS="$PWD/life-project/generated/LifeUI.hpp"
cmake --build . --target WebFrontLifeEmbedded
examples/WebFrontLifeEmbedded
```

Avec Visual Studio, lancez `examples\Debug\WebFrontLifeEmbedded.exe`, ou `examples\Release\WebFrontLifeEmbedded.exe` après une construction avec `--config Release`.

[LifeEmbedded.cpp](../examples/life/LifeEmbedded.cpp) remplace le projet de développement par le provider généré :

```cpp
#include "LifeFrontend.hpp"

webfront::demo::LifeAppWithAssets<webfront::fs::LifeUI> app;
app.cppFunction("life.step", &webfront::demo::nextLife);
app.show();
```

La recompilation est explicite. L'application fonctionne ensuite hors ligne, sans répertoire projet, callbacks de développement ni cache d'outils. Les prérequis de déploiement du moteur natif restent applicables : ceci ne fabrique pas un installateur.

[LifeFrontend.hpp](../examples/life/LifeFrontend.hpp) sélectionne `NativeOrBrowserFrontend` : fenêtre native disponible, sinon navigateur. Votre application peut choisir `NativeApp` ou `NativeAppWithAssets` lorsqu'une fenêtre native est obligatoire.

## Laisser un agent piloter votre application

Un agent peut vérifier les types, construire, prévisualiser, inspecter et cliquer l'interface de **votre application**, dans sa fenêtre et avec ses callbacks C++. Rien n'est activé par défaut.

<img src="images/automation-agent.svg" width="100%" alt="Transcription animée : connexion à l'URL MCP de l'application, vérification, compilation, aperçu, clic et appel d'un callback autorisé ; refus d'un callback privé">

*Transcription abrégée du test de régression `AutomationConsumerWindow`, exécuté sur une application réelle.*

Les autorisations sont fixées dans le code natif :

```cpp
#include <webfront/automation/Enable.hpp>

webfront::NativeApp app{project};
app.bootstrap("developer");
app.cppFunction("bf.render", render);
auto automation = webfront::automation::enableAutomation(
    app, {.grants    = {"check", "build", "preview", "inspect", "interact", "call"},
          .callbacks = {"bf.render"}});
app.show(automation->launchPage());
automation->close();
app.shutdown();
```

- **Visible.** L'application affiche son URL MCP, et le terminal annonce les autorisations.
- **Découvrable.** Chaque instance en cours publie son URL et le chemin de son `mcp.json` privé dans un enregistrement par utilisateur, jamais le jeton ; `claude --mcp-config PATH/mcp.json` ou tout client MCP s'y connecte.
- **Borné.** Chaque opération demande son autorisation ; seuls les callbacks nommément déclarés sont appelables. Des délais natifs arrêtent un renderer bloqué. Le code du projet conserve les droits de l'utilisateur : ce n'est pas un sandbox.
- **État lisible.** Avec l'autorisation `state`, l'agent lit ce que montrent les inspecteurs (fonctions enregistrées, navigateurs et tâches, watches), sans jamais écrire.
- **Optionnel.** Sans `enableAutomation`, rien n'est enregistré et aucun port n'est ouvert ; une build de distribution (`WEBFRONT_DISTRIBUTION`) refuse de le compiler.

Le [guide d'automation](AUTOMATION.md#automating-your-own-application) décrit permissions, découverte, délais et profil MCP.

## Offrir votre application à un assistant

L’application livrée peut exposer ses propres fonctions à des hôtes d’IA par MCP, et afficher l’une de ses pages dans leur conversation ([MCP Apps](https://modelcontextprotocol.io/extensions/apps/overview)). Une fonction se déclare une seule fois pour la fenêtre, le modèle et cette vue :

```cmake
webfront_mcp_view(MyApp NAME measure ENTRY ui/measure.html)
```

```cpp
#include <webfront/mcp/Application.hpp>

app.cppFunction("measure", measure, webfront::callers::localView,
                webfront::mcp::expose{.model = true, .app = true, .readOnly = true, .view = "measure", .description = "Measure a pin"});

auto mcp = webfront::mcp::serve(app, {.name = "bench"});
```

Le service n’écoute que sur la boucle locale et chaque lancement tire son propre jeton. Il est distinct de l’automatisation de développement ci-dessus et fonctionne en distribution. Tous les hôtes n’affichent pas les vues : les [hôtes essayés](PROJECT_STATUS.md) disent lesquels. [Guide du MCP de l’application →](APPLICATION_MCP.md) · [Exemple de mesure →](../examples/mcp-measure/)

**Laissez l’agent écrire la boucle.** Nouveau dans la version 1.6 : au lieu d’un tour du modèle par appel, un agent peut envoyer un script qui appelle vos fonctions exposées et ne renvoie que la réponse finale. Vous l’activez explicitement et choisissez les clients qui le voient :

```cpp
auto code    = webfront::mcp::code::CodeTools<App>::enable(app, {.clients = [](std::string_view client) { return client == "my-agent"; }});
auto service = webfront::mcp::serve(app, {.name = "bench", .offerTool = code->offer()});
code->attach(*service);
```

Dans l’[exemple `mcp-code`](../examples/mcp-code/), onze mesures prennent un tour au lieu de douze. Le script s’exécute dans un Worker, au sein d’un cadre isolé, avec des limites de durée et d’appels ; rien ne borne sa mémoire, ce qui peut coûter sa fenêtre à l’application. [Quand l’activer →](APPLICATION_MCP.md#when-to-enable-the-tools-that-run-scripts)

## Intégrer WebFront dans votre projet

L'implémentation réside dans `include/`. CMake apporte les implémentations C++ de transition et les réglages de plateforme :

```cmake
add_subdirectory(path/to/WebFront)
add_executable(MyApp main.cpp)
target_link_libraries(MyApp PRIVATE WebFront::WebFront)
```

En sous-projet, exemples et tests sont désactivés par défaut et les réglages de compilation internes ne se propagent pas à vos cibles. `WEBFRONT_BUILD_EXAMPLES=OFF` désactive aussi les exemples en construction autonome.

Avec GCC 16, l'analyse des modules C++ de CMake peut faire planter le compilateur dans stdexec. Pour une cible sans modules, ajoutez `webfront_disable_module_scan(MyApp)` après sa création. Si aucun de vos projets n'utilise les modules, `set(CMAKE_CXX_SCAN_FOR_MODULES OFF)` avant de créer les cibles est une autre possibilité. Voir les [détails en anglais](../README.md#use-webfront-in-your-project).

Pour activer la fenêtre native détectée :

```cmake
webfront_use_native_window(MyApp)
```

Puis sélectionnez le type d'application :

```cpp
#include <webfront/WebFront.hpp>

#if defined(WEBFRONT_NATIVE_WINDOW)
using App = webfront::WebFrontWithFrontend<webfront::frontend::NativeWebViewFrontend>;
#else
using App = webfront::WebFront;
#endif

int main() {
    App app;
    app.show();
}
```

Pour revenir au navigateur lorsqu'aucune session native ne peut s'ouvrir (SSH, conteneur ou CI, par exemple), choisissez `WebFrontWithFrontend<webfront::frontend::NativeOrBrowserFrontend>` sans `#if`. La raison du repli est annoncée. Les helpers fonctionnent aussi après CPM ; la [référence des frontends](FRONTENDS.md) décrit les sélections explicites.

Une application qui possède sa boucle utilise `app.start()` avec le navigateur système. Les fenêtres natives imposent leurs règles de thread : `show()` sur le thread principal pour WKWebView, WebKitGTK et CEF ; `UIThread` possible avec WebView2. Voir [l'intégration hôte](HOST_INTEGRATION.md) et [HostLoop.cpp](../examples/host-loop/HostLoop.cpp).

## Tester votre application

L'intégration optionnelle [Jasmine et CTest](CONSUMER_TESTING.md) exécute des specs sur la page réelle de l'application. Elle permet captures PNG, séquences d'images et lancement de programmes natifs explicitement autorisés par le propriétaire des tests, dans des espaces temporaires privés. Le parcours navigateur avec programmes natifs est validé sur Linux avec CEF ; le guide précise les autres limites. Ces programmes conservent les droits de l'utilisateur.

`webfront::embeddedFrontendAvailable` indique si un moteur embarqué est compilé ; `webfront::EmbeddedWebFront` le sélectionne.

## Construire et tester la bibliothèque

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release \
  -DWEBFRONT_EMBED_CEF=OFF -DWEBFRONT_ENABLE_TESTING=ON
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure --parallel 4
```

La configuration des tests télécharge et vérifie par SHA-512 l'environnement épinglé et les paquets du registre de test. Les ressources du cœur sont générées et vérifiées par CMake seul ; les constructions normales utilisent les en-têtes versionnés. Les tests navigateur demandent un moteur activé ; sous Linux, ils nécessitent Xvfb. Désactivez explicitement WebKitGTK avec `-DWEBFRONT_EMBED_WEBKITGTK=OFF` pour un parcours uniquement C++ si nécessaire.

`ctest -L fast` sélectionne les tests rapides. Les [tiers de tests](TEST_TIERS.md) précisent la matrice desktop par PR, les validations étendues et la CI ARM64. Le [guide contributeur](../AGENTS.md) contient les commandes, et les [mesures de tests](TEST_PERFORMANCE.md) expliquent le parallélisme et les verrous de ressources.

## Outils de construction sur les distributions LTS

CMake **3.31+** est requis, y compris en sous-projet sans tests. Ubuntu 22.04 fournit CMake 3.22.1 et Ubuntu 24.04 CMake 3.28.3 : installez une version plus récente. Git 2.34.1 convient aux contrôles du dépôt.

Une installation Python isolée évite de remplacer l'outil système. Installez `python3-venv` si nécessaire, puis :

```bash
python3 -m venv "$HOME/.local/share/webfront-tools"
"$HOME/.local/share/webfront-tools/bin/python" -m pip install 'cmake>=3.31,<4'
export PATH="$HOME/.local/share/webfront-tools/bin:$PATH"
cmake --version
ctest --version
```

L'installation de CMake elle-même ne demande pas de droits root. Répétez l'export de `PATH` dans chaque shell de construction, ou placez-le dans votre profil. Le [dépôt APT Kitware](https://apt.kitware.com/) est une alternative. Mettre CMake à jour ne met pas le compilateur à jour : GCC 11 fourni par défaut sous Ubuntu 22.04 reste insuffisant. Voir la [décision sur les outils](adr/ADR-022-profils-et-niveaux-de-support.md).

## Contrats et limites

- Le serveur HTTP/WebSocket appartient à WebFront et tourne en arrière-plan. Les callbacks s'exécutent séquentiellement sur son thread : évitez de le bloquer. Les appels navigateur peuvent partir des threads hôtes pendant la vie de l'application. Les coroutines applicatives appartiennent à `app.spawn` ou `ui.spawn` ; voir [exécution et annulation](ASYNC_EXECUTION.md).
- Les appels JavaScript vers C++ renvoient toujours des Promises. En C++, `ui.jsFunction(name)(...)` est sans retour ; `ui.jsFunction<R>(name)(...)` renvoie un `std::future<R>`. Fonction absente, exception, réponse mal formée et déconnexion font échouer l'appel typé. Un appel peut être annulé ou limité dans le temps (`cppFunction(name, {signal, timeout})`, `timeout(d)` en C++) ; les futures n'exposent pas d'annulation.
- Une connexion perdue n'est rouverte que si la page règle `webFront.reconnect` ; rien n'est rejoué et C++ voit un nouvel `UI`.
- Le pont transporte scalaires, chaînes, tuples, tableaux numériques typés, bitsets, les conteneurs de la bibliothèque standard, imbriqués (séquences, ensembles, tables, `std::optional`, `std::variant` et `std::expected`), et les structures décrites avec `webfront::bridge::Struct<T>` ([types du pont](BRIDGE_TYPES.md)). Les objets non décrits ne le traversent pas. Chaînes et messages sont bornés par la politique de taille (64 Mio par défaut) ; à partir de 65 536 octets, les chaînes utilisent l'encodage long.
- L'environnement de développement et l'accès aux fichiers du projet sont destinés au code local de confiance, sans sandbox. Seuls les paquets compatibles navigateur sont pris en charge ; ni scripts d'installation ni extensions natives ne sont exécutés. `wf check` vérifie les types séparément de la compilation.
- Le [pseudo-terminal natif](PTY.md) relie un programme choisi par l’application à xterm.js sous Linux, macOS et Windows, après activation explicite.
- L'adaptateur optionnel [`@webfront/react`](REACT.md) apporte stores C++ avec regroupement des mises à jour et îlots React. `WebFrontLifeReact` montre un panneau C++ dans React ; son archive est préparée localement pour publication au registre.
- Linux embarqué dispose d'une CI ARM64 et de preuves sur Orin Nano. Les autres cartes, cibles sans OS et microcontrôleurs ne sont pas qualifiés globalement. Pour HTTPS et WSS, voir [l'écoute TLS optionnelle et la recette de déploiement distant](TLS.md). L'authentification des clients reste à la charge de l'application.
- Installateurs, accessibilité et déploiement des moteurs natifs restent propres au produit. L'[état du projet](PROJECT_STATUS.md) fait référence pour les validations et limites ; l'[historique](CHANGELOG.md) décrit les migrations et ruptures de compatibilité.

## Licence

WebFront est proposé sous double licence **Apache-2.0 OU CECILL-B**, au choix. Vous pouvez l'utiliser, le modifier et le redistribuer sous l'une de ces licences sans devoir respecter les deux simultanément. [LICENSE](../LICENSE) contient les textes complets, dont les versions française et anglaise de CeCILL-B.

Les composants tiers conservent leurs licences et notices ; le choix de licence WebFront ne les remplace pas.

[Site](https://webfront.fr/fr/) · [Livre](https://webfront.fr/fr/book/) · [Environnement de développement](DEVELOPER_ENVIRONMENT.md) · [Décisions d'architecture](adr/README.md) · [Contribuer](../.github/CONTRIBUTING.md)
