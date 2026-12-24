# ADR-022 : Profils de compilateurs et niveaux de support

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.6 | 2026-12-23 | Acceptée | Ambroise Leclerc | MSVC 14.44 (Visual Studio 2022) devient le minimum déclaré sous Windows, niveau S2, prouvé par le job `msvc-2022` (#1168). | Branche `1168-msvc-14-44`. |
| 1.5 | 2026-12-21 | Acceptée | Ambroise Leclerc | Android : la ligne du tableau dit ce qui existe (le frontend `AndroidWebViewFrontend`, ses jobs `android-direct-view` et `android-life`, une tablette qualifiée à la main) ; le niveau reste S3 ; les conditions d'un niveau supporté sont écrites (section « Conditions d'un niveau supporté sur Android ») au lieu d'être implicites. | Branche `1089-android-release-readme`. |
| 1.4 | 2026-12-18 | Acceptée | Ambroise Leclerc | Android : le job `android-emulator` (chaque PR) compile la bibliothèque pour `x86_64` et `arm64-v8a` et passe les scénarios de `test/mobile/` sur un émulateur API 35, un processus par scénario (#1088). Le niveau reste S3 : sans frontend, rien d'autre n'est prouvé. | Branche `1088-android-ci`. |
| 1.3 | 2026-12-18 | Acceptée | Ambroise Leclerc | iOS et iPadOS : les jobs `ios-simulator` (chaque PR) et `ios-consumer` (hebdomadaire et vers `master`) prouvent le niveau S3 sur simulateur (#1098). | Branche `1098-ios-ci`. |
| 1.2 | 2026-12-18 | Acceptée | Ambroise Leclerc | Profil AppleClang pour iOS et iPadOS (#1092) : Xcode 27.3, iOS 16.4, niveau S3. | Branche `1092-ios-toolchain`. |
| 1.1 | 2026-11-11 | Acceptée | Ambroise Leclerc | Audit CMake, plancher commun 3.31 et Git des distributions LTS. | Présente modification (#527). |
| 1.0 | 2026-11-11 | Acceptée | Ambroise Leclerc | Plancher GCC 13 S2, profils et clause de sortie. | Présente modification (#525). |

## État

Acceptée le 2026-11-11 : option B de #525, choisie par le mainteneur.

## Contexte

« Un compilateur C++23 » ne définit pas une matrice qualifiée. GCC 13 compile les
interfaces et exemples actuels ; #525 rapporte une qualification sur Orin avec GCC
13.4, hors sanitizers. #548 fournit déjà le job Linux aarch64. Les faux positifs
libstdc++ sous `-Wnull-dereference` rendent coûteux un second engagement `-Werror`.
Les corrections de compatibilité de #526 sont distinctes du plancher de compilateur.

## Décision

| Profil | Niveau | Engagement et limites |
| --- | --- | --- |
| GCC 16, Linux | S1, référence | Suite desktop à chaque PR, avertissements en erreurs ; tiers étendus selon TEST_TIERS. |
| GCC 13, Linux aarch64 | S2, best effort | Minimum déclaré pour les en-têtes et exemples ; compilation de toutes les cibles, tests rapides puis ASan/UBSan sur ces tests, chaque semaine et sur les PR vers master. Sans `-Werror`, sans navigateur. |
| Clang 23, Linux | S2 | Qualification des consommateurs, CEF et sanitizers dans les jobs étendus ; aucun plancher antérieur qualifié. |
| NDK r30 (Clang 21), Android API 28, `x86_64` et `arm64-v8a` | S3 | Bibliothèque compilée pour les deux ABI, scénarios de `test/mobile/` passés sur l'émulateur `x86_64` (API 35) par `android-emulator`, puis une application réelle construite depuis l'AAR (`AndroidWebViewFrontend` : page, ressources et pont sans socket ni permission, cycle de vie, comportements web) par `android-direct-view` et le jeu de la vie par `android-life`, à chaque PR. Une tablette (CUBOT Tab S9, Android 13, arm64-v8a, WebView 159) qualifiée à la main le 2026-12-21, rien d'autre sur appareil : rien n'est annoncé comme supporté. Voir « Profil Android » et « Conditions d'un niveau supporté sur Android ». |
| MSVC, AppleClang | S1 sur les images CI | Versions fournies par windows-2025 et macos-26 ; pas de promesse pour les versions antérieures, sauf MSVC 14.44 ci-dessous. |
| MSVC 14.44 (Visual Studio 2022 17.14), Windows x64 | S2 | Minimum déclaré sous Windows : bibliothèque, exemples, frontend WebView2 et tests compilés avec avertissements en erreurs, puis tests rapides, chaque semaine et sur les PR vers master (job `msvc-2022`, image windows-2022). Sans suite navigateur. L'engagement cesse avec le retrait de cette image. |
| AppleClang d'Xcode 27.3, iOS et iPadOS 16.4 | S3 | Bibliothèque et frontend `UIKitWKWebViewFrontend` compilés pour le simulateur et pour l'appareil (`arm64`) ; scénarios unitaires de `test/mobile/`, application réelle (page, ressources et pont sans socket, deux scènes, perte du processus web, arrière-plan) et projet consommateur passés sur le simulateur, par le job `ios-simulator` à chaque PR et `ios-consumer` chaque semaine et vers `master`. Aucun appareil physique, aucun iPad, aucune version d'iOS antérieure à celle du runner : le niveau reste S3 et rien n'est annoncé comme supporté au-delà du simulateur. |

S1 décrit la validation de référence à chaque PR ; S2 une validation périodique
limitée à son profil. Un échec S2 rend le job rouge et demande une investigation ;
ce niveau ne promet ni tous les tiers, ni tous les avertissements en erreurs.
Les commandes et déclencheurs exacts sont dans [TEST_TIERS](../TEST_TIERS.md).
GCC 11 et 12 ne sont pas visés. Un compilateur et sa bibliothèque standard doivent
fournir notamment `<expected>` et `<format>`, les concepts et les coroutines.
Le minimum GCC ne s'applique pas à la réflexion C++26 (GCC 16) ni à mddlog
(GCC 16.1 exactement). Il ne qualifie pas à lui seul un BSP, CUDA ou un NDK.

Le plancher passe à GCC 14 dès qu'une des conditions suivantes est satisfaite :

- une fonctionnalité GCC 14 simplifie nettement un en-tête public ;
- un défaut de génération de code GCC 13 est démontré ;
- une dépendance épinglée exige un compilateur plus récent ;
- Scarthgap atteint le 30 avril 2028.

Ce relèvement est annoncé comme rupture dans le changelog, avec sa cause et les
profils CI mis à jour. Une montée de dépendance doit donc vérifier ce plancher.

## Profil iOS et iPadOS (#1092)

Observé le 2026-12-18 avec Xcode 27.3 (SDK iOS 27.3, `cmake/toolchains/ios.cmake`, C++23, `-Werror` du projet) :

- la bibliothèque et les 332 scénarios de `test/mobile/` compilent avec la cible de déploiement **16.4** et passent sur le
  simulateur iPhone (iOS 27.3, `xcrun simctl spawn`) ; ils compilent et se lient aussi pour `iphoneos`. Coroutines,
  `<expected>`, `<format>`, `std::stop_token`, `std::jthread`, `std::filesystem`, stdexec et stdnet n'ont demandé aucune
  adaptation ; le serveur HTTP et le WebSocket de la bibliothèque fonctionnent sur boucle locale dans le simulateur.
- Écarts : `getentropy` et `<sys/random.h>` n'existent pas dans le SDK iOS (corrigé par `arc4random_buf`) ; `std::from_chars`
  flottant n'est disponible qu'à partir d'iOS 26 (utilisé seulement par `testing/Host.hpp` et un exemple, pas par la
  bibliothèque) ; `system()`, `posix_spawn_file_actions_addchdir_np` et `libproc.h` manquent (outils de test, composant PTY).
- **16.4** est le minimum proposé : il égale le minimum macOS 13.3 du frontend WKWebView (`isInspectable`), aucune API du
  noyau n'impose plus haut. Ce minimum n'est qualifié qu'à la compilation : les tests ont tourné sur un seul simulateur,
  iOS 27.3. Il sera confirmé, ou relevé, par le frontend et les simulateurs de #1098.
- Non vérifié : un appareil physique, un iPad, une version d'iOS antérieure à 27.3 à l'exécution, la compilation avec un Xcode plus ancien, x86_64.

## Profil Android (#1082)

Observé le 2026-12-18 avec le NDK r30 (`30.0.14904198`, Clang 21, libc++ du NDK, `-Werror` du projet), `ANDROID_PLATFORM=android-28`,
C++23 :

- la bibliothèque et les 333 scénarios de `test/mobile/` compilent pour `x86_64` et `arm64-v8a` ; sur l'émulateur `x86_64` (API 35, quatre
  cœurs) les scénarios passent dans 7 exécutions complètes sur 8 quand ils partagent un processus : l'exécution restante a eu un ou deux
  échecs de scénarios qui dépendent du temps (diffusion, flux, transport par canal : une scène différente à chaque fois) et qui passent
  seuls. Chacun dans un processus à part, comme CTest, les 336 scénarios ont passé six exécutions sur six (#1088) : c'est ce que fait le
  job `android-emulator`, sans nouvelle tentative, un échec est signalé. Coroutines, `<expected>`, `<format>`, `std::stop_token`, `std::jthread`, `std::filesystem`, stdexec et
  stdnet n'ont demandé aucune adaptation ; le serveur HTTP et le WebSocket fonctionnent sur la boucle locale de l'émulateur, et les
  scénarios de la vue directe (`listen = false`) passent.
- Écarts : `std::timespec_get` n'existe qu'à partir de l'API 29 (corrigé dans le lanceur des tests par `std::chrono`) ; `getentropy`
  n'existe qu'à partir de l'API 28, ce qui fixe le **niveau d'API minimal à 28** pour la bibliothèque. Les scénarios qui lisent des fichiers du dépôt
  (`js/core`, `test/web/fixtures/tls`) les trouvent dans la copie que pousse `test/mobile/run-android.sh`.
- Alignement des pages : les segments `LOAD` de l'exécutable sont alignés sur 16 Kio (`0x4000`) pour les deux ABI avec le NDK r30,
  sans option particulière.
- **NDK r30** est le plancher proposé parce que c'est le seul observé ; aucune version antérieure n'a été essayée. Il sera confirmé ou
  relevé par `android-emulator`, qui installe ce NDK : aucun autre n'est essayé.
- Non vérifié : un API inférieur à 35 à l'exécution sur émulateur, un NDK plus ancien, `armeabi-v7a` et `x86`. Un appareil physique l'a été une fois, à la main (#1088, 2026-12-21) : CUBOT Tab S9, Android 13 (API 33), `arm64-v8a`, Android System WebView 159.0.8154.107 ; Hello World, la vue directe (cycle de vie et comportements web) et le consommateur passent, ce qui ne qualifie pas les autres appareils ni les autres versions de la WebView.

## Conditions d'un niveau supporté sur Android

Android reste S3 tant que ces conditions ne sont pas réunies ; elles sont posées pour que le passage soit une décision explicite du mainteneur,
qui en fixe les seuils, et non une dérive de la documentation :

1. **Appareils et WebView annoncés.** L'API minimale et les versions d'Android System WebView couvertes sont écrites, avec les appareils qui les
   prouvent. Aujourd'hui : une tablette, une version de WebView sur appareil (159), 124 sur l'émulateur.
2. **Plus d'un appareil**, d'un constructeur différent, la qualification étant rejouable (`test/mobile/AndroidDeviceReport.sh` et les scripts de `test/mobile/`).
3. **Une release réelle** dont l'AAR est joint et consommé depuis elle ([ADR-033](ADR-033-distribution-par-plateforme.md), job `android-aar` de `ReleaseVersion.yml`).
4. **Les observations manuelles de #1088** faites ou leur limite écrite : le temps accordé par le système avant de suspendre ou de terminer le processus, un
   processus de rendu tué pour manque de mémoire, une WebView mise à jour pendant l'exécution.
5. **Le format de fil** : tant que le projet est en pré-alpha, un changement du protocole binaire reste possible ; le support suppose de le geler pour Android
   ou de dire qu'il peut changer.

Le périmètre de la vue directe (une page par application, ni MCP ni mode code, pas de suite Jasmine partagée) est une limite documentée, pas une condition.

## Éléments vérifiés et portée des preuves

- [stdexec en amont](https://github.com/NVIDIA/stdexec) annonce GCC 12 ; cela ne
  remplace pas la compilation de la révision épinglée par stdnet.
- [CUDA 13.2, tableau 3](https://docs.nvidia.com/cuda/archive/13.2.0/cuda-installation-guide-linux/index.html#host-compiler-support-policy)
  accepte GCC 6 à 15 sur x86_64 et Arm64 SBSA. La limite GCC 13 rapportée pour
  CUDA 12.6 ne doit donc pas être extrapolée à CUDA 13.2. Cela ne constitue pas
  une qualification WebFront avec nvcc ni de toutes les variantes JetPack.
- L'image [Ubuntu 24.04](https://github.com/actions/runner-images/blob/main/images/ubuntu/Ubuntu2404-Readme.md)
  est mutable : le job S2 impose `gcc-13`/`g++-13`, vérifie sa version et aarch64.
  Le job portability historique sans sélection explicite ne prouve pas à lui seul
  un plancher ; il imprime désormais le compilateur effectivement choisi.
- Aucun BSP NXP i.MX précis n'est sélectionné dans #525. Sa version GCC reste à
  vérifier dans le manifeste du BSP retenu ; aucune qualification i.MX n'est annoncée.

## Outils de construction, distributions LTS (#527)

Le plancher reste **CMake 3.31** pour le dépôt et les consommateurs
`add_subdirectory`/CPM, même sans exemples ni tests. Il s'agit d'un choix de
support commun, pas d'une commande 3.31 indispensable à la bibliothèque. Abaisser
le plancher consommateur à 3.28 demanderait une qualification séparée des
dépendances épinglées et des générateurs ; le présent audit statique ne la remplace
pas. Aucun second plancher n'est annoncé. L'adaptateur mddlog garde ses exigences
4.0–4.3 et sa qualification macOS 4.3.1, décrites dans son guide.

Audit des `CMakeLists.txt`, de `cmake/`, `js/core/*.cmake` et `test/cmake/`, comparé
aux notes de version officielles [3.29](https://cmake.org/cmake/help/v3.31/release/3.29.html),
[3.30](https://cmake.org/cmake/help/v3.31/release/3.30.html) et
[3.31](https://cmake.org/cmake/help/v3.31/release/3.31.html) :

| Chemin | Usages pertinents et fonctionnalités après 3.28 |
| --- | --- |
| Consommateur ordinaire : racine, frontends, `ModuleScan`, helpers publics | Pas d'usage identifié après 3.28. `CMP0155` et `CXX_SCAN_FOR_MODULES` datent de 3.28 ; `cmake_language(DEFER)` de 3.19. La lecture de CMP0155 avant le minimum exclut aussi un simple abaissement à 3.22. |
| Ressources embarquées : `js/core/*.cmake` | Pas d'usage identifié après 3.28 : `cmake_path` (3.20), lecture/écriture de fichiers, expressions régulières, génération de cibles et contrôles de fraîcheur. |
| Provisionnement et Jasmine optionnel : `WebFrontBootstrap`, `WebFrontRegistry`, `WebFrontJasmine` | Pas d'usage identifié après 3.28 : JSON (3.19), `file(COPY_FILE)` (3.21), `ARCHIVE_EXTRACT` (3.18), téléchargements avec `TLS_VERIFY` et délais. Pas de `TLS_VERSION` (3.30). |
| Contributeur : `DeveloperCompatibility.cmake`, `test/cmake/` et cibles de tests | Les minima explicites restent 3.31. Les opérations de table de compatibilité, archives, sous-configurations et `ctest --output-junit` n'imposent pas elles-mêmes une version après 3.28. Le test mddlog désactive `CXX_MODULE_STD` (3.30), en complément de la désactivation du scan. Les tests de réflexion GCC 16 sélectionnent C++26, dont la prise en charge complète arrive en 3.30. |
| Adaptateur mddlog activé | `CXX_MODULE_STD` (3.30), `CMAKE_CXX_COMPILER_IMPORT_STD` et portes expérimentales `import std` ; les contrôles de version imposent déjà CMake 4.x avant la découverte du compilateur. Hors du chemin header-only ordinaire. |

Ni `CODEGEN`, ni politique CMP016x/CMP017x explicite, ni expression génératrice
introduite après 3.28 n'a été identifiée dans ces chemins ordinaires. Les
politiques implicites sélectionnées par `cmake_minimum_required(3.31)` et le code
téléchargé de CPM/stdnet/stdexec et des moteurs restent aussi à qualifier avant
un éventuel abaissement ; cet inventaire ne promet pas leur compatibilité 3.28.

Ubuntu 22.04 fournit CMake 3.22.1 et Ubuntu 24.04 3.28.3 : installer un CMake tiers
est donc nécessaire. Le [README](../../README.md#build-tools-on-lts-distributions)
donne une installation isolée avec Python et un lien vers le dépôt APT Kitware.
La racine et `DeveloperCompatibility.cmake` indiquent ce chemin avant leur rejet
d'une version trop ancienne. La version livrée par un BSP Yocto doit être lue
dans son manifeste ; aucune version Scarthgap n'est déduite de cet audit.

Git 2.34.1 reste utilisable pour `NoAiAttributionRegression`. `--no-graph`, déjà
retiré par 808a095, ne protège d'aucune configuration qui active le graphe :
`log.graphColors` en définit seulement les couleurs. Le traitement des clés
`log.*` dans les sources Git [2.34.1](https://github.com/git/git/blob/v2.34.1/builtin/log.c)
et [courantes](https://github.com/git/git/blob/master/builtin/log.c), ainsi que la
[référence de configuration](https://git-scm.com/docs/git-config), ne fournit pas
de clé `log.graph`. Les alias ne remplacent pas la commande interne `log`.
Les options qui désactivent signatures, notes, décoration, patch et couleurs
restent nécessaires au cadrage des enregistrements et sont conservées ; le test
existant couvre les réglages utilisateur et les commits signés. On ne relève
donc pas le minimum Git pour une option défensive inutile.

## Alternatives et conséquences

L'option A laisse les régressions silencieuses. L'option C (GCC 14) exclut les
outillages GCC 13 alors que le code actuel compile. L'option D impose les coûts
des faux positifs et de tous les tiers à deux générations éloignées de GCC.
L'option B garde une voie pour les systèmes embarqués, au prix d'un gel partiel
des fonctionnalités publiques et d'un passage sanitizer supplémentaire en CI.
Les anciennes versions Clang ne reçoivent pas un minimum déduit des seules
fonctionnalités : leur qualification nécessite des tests à l'exécution avec une
bibliothèque standard identifiée. NDK et AppleClang restent des profils distincts.
