# ADR-033 : Distribuer WebFront par plateforme sans rendre de code compilé obligatoire

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-18 | Proposée | Ambroise Leclerc | Décision initiale (#1102) : statut et emplacement du code hôte d'une plateforme, forme des paquets Android, iOS, Yocto et ESP-IDF, accord des versions entre l'hôte et les en-têtes. | Branche `1102-adr-distribution-plateformes` |
| 1.1 | 2026-12-18 | Proposée | Ambroise Leclerc | iOS tranché (#1097) : le frontend iOS n'a aucun code hôte compilé, donc aucun `platform/ios/` et aucun XCFramework ; le Swift Package est engendré depuis l'installation, hors de la racine du dépôt, et la liste fermée de la racine n'est pas modifiée. | Branche `1097-ios-distribution` |
| 1.2 | 2026-12-19 | Proposée | Ambroise Leclerc | Android tranché pour le paquet (#1087) : `platform/android/` (liste fermée de la racine amendée), AAR en Java sans binaire natif, module Prefab en en-têtes seuls (stdnet et stdexec fusionnés), version de l'hôte lue dans les en-têtes et refus d'un écart par `WebFrontHost.requireHeaders`. L'hôte ne contient pas encore de frontend (#1083, #1084). | Branche `1087-android-aar` |
| 1.3 | 2026-12-21 | Proposée | Ambroise Leclerc | Publication de l'AAR tranchée par le mainteneur (#1087) : une release l'attache en archive d'un répertoire Maven avec son SHA-256 (`ReleaseVersion.yml`), sans registre public ; Maven Central est prévu quand le projet sera viabilisé. | Branche `1087-android-aar-release-asset` |
| 1.4 | 2026-12-24 | Proposée | Ambroise Leclerc | SwiftUI tranché (#1134) : la bibliothèque n'offre pas de vue `UIViewControllerRepresentable`, qui serait du Swift compilé par WebFront ; le guide donne celle que l'application écrit, et le simulateur la vérifie. L'absence d'XCFramework est confirmée : il n'y a rien de compilé à y mettre. | Branche `1134-ios-decisions` |

## État et chronologie

**Proposée** le **2026-12-18** (issue #1102), révisée le **2026-12-24**. Les paquets iOS (#1097) et Android (#1087) ont chacun construit un projet
consommateur depuis leur paquet ; la décision sera acceptée quand leurs frontends l'auront confirmée. Les points marqués **à trancher** attendent une mesure ou le choix du mainteneur.

## Contexte

L'[ADR-001](ADR-001-coeur-cpp23-header-only.md) pose un cœur en en-têtes et qu'« aucune bibliothèque compilée ne saurait
devenir obligatoire ». L'[ADR-010](ADR-010-composants-et-outils-optionnels.md) rend les composants facultatifs.
L'[ADR-028](ADR-028-distribution.md) décrit le paquet CMake installé, le port vcpkg et la recette Conan, tenus dans
`cmake/packaging/`, qui construisent le dépôt où ils se trouvent.

Les plateformes de l'épique #498 n'entrent pas toutes dans ce cadre :

- **Android.** `android.webkit.WebView` est une API Java. Ses rappels (`WebViewClient`, `WebMessageListener`) sont des classes
  à dériver, ce que JNI ne sait pas faire sans bytecode : un port Android contient du code Kotlin ou Java, compilé par Gradle
  et livré dans un AAR. Le C++ de l'application est compilé par son propre build (NDK, CMake).
- **iOS et iPadOS.** Le frontend macOS atteint WebKit par le runtime Objective-C depuis des en-têtes C++
  (`frontend/WKWebView.hpp`), sans fichier `.mm`. La même technique vaut pour UIKit : aucun code compilé n'est requis par
  nature. Une application Swift attend toutefois un Swift Package ou un XCFramework.
- **Yocto.** Une couche de recettes, hors ligne, dont les révisions doivent être celles que WebFront teste.
- **ESP-IDF.** Un composant décrit par un manifeste, compilé par le build de l'application.

Rien ne dit aujourd'hui où vit ce code, qui le compile, ni comment il reste accordé aux en-têtes. La racine suivie du dépôt
est une liste fermée (cas `RepositoryLayout`). Le format de fil (`WebFront.js`, `Messages.hpp`) évolue d'un seul tenant
(ADR-003) : un hôte et des en-têtes de versions différentes ne se comprennent pas forcément.

## Décision

1. **Le cœur reste en en-têtes.** La règle de l'ADR-001 est inchangée et s'entend ainsi : aucune plateforme existante,
   aucun frontend existant et aucune application qui ne choisit pas un port mobile ne compile, ne lie ni ne télécharge quoi
   que ce soit de plus. Un port qui ne peut pas se passer de code hôte le range parmi les composants facultatifs de
   l'ADR-010.
2. **Le code hôte est l'adaptateur de sa plateforme, et rien d'autre.** Il crée la vue, relaie les octets du pont et les
   requêtes de ressources, et transmet le cycle de vie. Il ne décode aucun message de l'ADR-003, ne décide d'aucune
   politique de contenu et n'expose aucune API applicative : ces rôles restent au C++ des en-têtes, pour que le
   comportement d'une plateforme soit celui que les suites communes prouvent.
3. **Le plus possible en en-têtes.** Le frontend iOS suit la technique du frontend macOS et partage son code WebKit ; il
   n'a pas de code hôte compilé tant que les API publiques d'UIKit s'atteignent ainsi. Une vue SwiftUI ne
   s'écrit qu'en Swift : l'application la tient (`docs/IOS.md`), sur un contrôleur qu'elle garde. Du côté Android, la partie JNI est
   en en-têtes (`RegisterNatives`), seule la partie Kotlin ne l'est pas.
4. **Le code hôte vit dans ce dépôt, hors de `include/`**, sous `platform/<plateforme>/` (`platform/android/` d'abord),
   versionné, relu et testé avec les en-têtes dont il dépend. La liste fermée de la racine et le cas `RepositoryLayout`
   sont amendés dans la demande de fusion qui crée ce répertoire, pas avant. Aucun binaire n'y est suivi.
5. **Recettes et manifestes avec ceux de l'ADR-028**, dans `cmake/packaging/` : la couche Yocto (`meta-webfront`), le
   manifeste du composant ESP-IDF et ce que demandent Gradle ou SwiftPM pour construire leur paquet. Ils construisent le dépôt où ils se
   trouvent et épinglent les révisions de `cmake/WebFrontDependencies.cmake` (cas `PackagePins`).
6. **Forme des paquets.**

   | Plateforme | Paquet | Contenu | Ce qui est compilé chez l'application |
   | --- | --- | --- | --- |
   | Android | AAR | classes Java de l'hôte (Kotlin n'est pas nécessaire), en-têtes exposés par Prefab comme module en en-têtes | tout le C++, par le NDK de l'application |
   | iOS, iPadOS | Swift Package **en-têtes seuls**, engendré depuis l'installation (`cmake/packaging/swift/`) ; aucun XCFramework | en-têtes (avec stdnet et stdexec épinglés) et un `Package.swift` dont la cible ne contient aucun code compilé | tout le C++ |
   | Yocto | couche `meta-webfront` | recette des en-têtes (paquet `-dev`), `ptest` des tests unitaires, recette d'un exemple | l'application |
   | ESP-IDF | composant | manifeste et en-têtes | l'application |

   WebFront ne publie aucune bibliothèque native précompilée (`.so`, `.a`) : pas de matrice d'ABI à tenir, pas de
   bibliothèque standard imposée, et les options de compilation restent celles de l'application. `find_package(WebFront)`
   et `add_subdirectory` restent les voies normatives sur toutes les plateformes ; les paquets ci-dessus s'y ajoutent.
7. **Une seule version.** Chaque paquet porte le numéro de version de `WebFront.hpp`. L'hôte annonce sa version à
   l'adaptateur C++ lorsqu'il s'y attache ; un écart est refusé avec un diagnostic qui nomme les deux versions, avant tout
   échange de messages.
8. **Aucune publication n'est décidée ici.** Comme le port vcpkg et la recette Conan, chaque paquet se construit depuis
   le dépôt où il se trouve, par une commande documentée, et les tests le consomment depuis un registre local, comme le
   registre npm de test. Publier dans un registre public (Maven Central, registre de paquets Swift, index de couches)
   reviendrait sur « WebFront ne publie aucun paquet » ([DISTRIBUTION](../DISTRIBUTION.md)) : le mainteneur a tranché
   (révision 1.3) que l'AAR est, pour l'instant, **attaché à chaque release** (archive du répertoire Maven et son SHA-256,
   construites par `ReleaseVersion.yml`), sans registre public. Maven Central est prévu quand le projet sera viabilisé ; il
   reste hors de cette décision, comme les registres des autres plateformes.

## Options écartées et motifs

- **Un dépôt de distribution par plateforme.** Sépare l'hôte du format de fil dont il dépend : une évolution de l'ADR-003
  demanderait des demandes de fusion coordonnées et une matrice de compatibilité que rien ne teste.
- **Livrer une bibliothèque native précompilée par ABI.** Rend un binaire obligatoire, fige la bibliothèque standard et
  les options de l'application, et contredit l'ADR-001 pour un gain de temps de compilation que rien n'a mesuré.
- **Écrire l'hôte Android en C++ par JNI seul.** JNI ne dérive pas une classe Java sans bytecode : il faudrait engendrer
  ou embarquer du dex, plus obscur que quelques classes Kotlin lisibles.
- **Un hôte iOS en Swift ou en Objective-C++ dès le départ.** Ajoute un langage et un artefact compilé alors que le
  frontend macOS prouve que les en-têtes suffisent ; à rouvrir si une API d'UIKit l'exige.
- **Ranger le code hôte sous `include/` ou `cmake/`.** Le premier installe des sources qui ne sont pas des en-têtes C++ ;
  le second mêle des sources d'application à des modules de build.

## Conséquences

- **Bénéfice :** un port mobile n'ajoute rien aux autres plateformes, et son hôte évolue dans la même demande de fusion
  que le format de fil.
- **Coût accepté :** la racine du dépôt gagne une entrée ; la CI gagne Gradle, et un job par paquet.
- **Coût accepté :** l'application compile tout le C++ de WebFront pour chaque ABI qu'elle vise.
- **Risque levé pour iOS (#1097) :** un Swift Package exige un `Package.swift` à la racine du dépôt qu'il désigne ; celui d'iOS est
  engendré hors du dépôt, depuis l'installation (`cmake/packaging/swift/WebFrontSwiftPackage.cmake`), comme paquet local : la liste
  fermée de la racine n'est pas modifiée. Une publication par URL de dépôt demanderait un dépôt miroir : elle reste à trancher (point 8).
- **Limite :** cette décision ne dit rien de la signature, des boutiques d'applications ni des identités de publication,
  qui restent à l'application (ADR-028).

## Critères d'acceptation

1. Un projet consommateur Android se construit en CI depuis l'AAR installé dans un registre local, sans accès au dépôt.
2. Un projet consommateur iOS se construit en CI depuis le paquet, sur le simulateur ; la forme du paquet est
   arrêtée et la ligne du tableau mise à jour (faite : #1097 ; le job de CI est celui de #1098).
3. Un écart de version entre l'hôte et les en-têtes est refusé par un test.
4. `AddSubdirectoryConsumer`, `InstalledPackageConsumer` et la CI des plateformes existantes passent sans option nouvelle.

## Prescriptions d'implémentation et de génération de code

- Ne rien ajouter aux cibles `WebFront::WebFront` et au paquet CMake installé pour un port mobile : son hôte et ses
  recettes ne se construisent que si l'application les demande.
- Ne suivre aucun binaire, aucune archive et aucune dépendance tierce dans `platform/` ; les dépendances de l'hôte
  (androidx.webkit) sont déclarées avec une version exacte.
- Garder l'hôte sans logique de pont : tout octet qu'il reçoit est remis tel quel au C++.
- Créer `platform/` et amender `test/cmake/CheckRepositoryLayout.cmake` dans la même demande de fusion.
- Ne pas annoncer un paquet comme disponible avant que son projet consommateur passe en CI.

## Sources et vérification

- [ADR-001](ADR-001-coeur-cpp23-header-only.md), [ADR-003](ADR-003-protocole-binaire-et-bornes.md),
  [ADR-010](ADR-010-composants-et-outils-optionnels.md), [ADR-017](ADR-017-acces-direct-aux-frontends.md),
  [ADR-022](ADR-022-profils-et-niveaux-de-support.md), [ADR-028](ADR-028-distribution.md).
- Précédents dans le dépôt : [frontend macOS en en-têtes](../../include/webfront/frontend/WKWebView.hpp),
  [recettes vcpkg et Conan](../../cmake/packaging), extension WebKitGTK compilée par le build de l'application
  ([WebFrontSharedImages](../../cmake/WebFrontSharedImages.cmake)).
- [Disposition du dépôt](../../test/cmake/CheckRepositoryLayout.cmake), [distribution](../DISTRIBUTION.md),
  [compilation croisée](../CROSS_COMPILING.md).
- Android : [Prefab](https://google.github.io/prefab/) et
  [bibliothèques natives dans un AAR](https://developer.android.com/build/native-dependencies) ; ces deux points ne sont
  pas vérifiés dans ce dépôt.
