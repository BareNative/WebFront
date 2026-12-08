# ADR-028 : Distribuer une application sans imposer d'outil, de clé ni de serveur

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-05 | Proposée | Ambroise Leclerc | Périmètre de la distribution : paquets, empaquetage, SBOM et mise à jour ; première livraison, le SBOM (#762). | Branche `762-distribution` |
| 2.0 | 2026-12-05 | Acceptée | Ambroise Leclerc | Formats retenus : paquet CMake installé, port vcpkg et recette Conan, DEB/DMG/NSIS, signature ECDSA P-256 et remplacement avec retour arrière (#762). | Branche `762-packages` |

## État et chronologie

**Acceptée.** Décision initiale : **2026-12-05** (version 1.0) ; acceptée avec ses formats en version 2.0.

## Contexte

WebFront se consommait par `add_subdirectory` ; l'installeur, la signature et la mise à jour d'une application étaient à sa
charge. Une application soumise à des exigences de traçabilité doit énumérer ce qu'elle embarque, dont des dépendances C++
épinglées par WebFront et des paquets npm que seul le verrou connaît.

## Décision

1. **Paquets.** `install()` produit un paquet CMake `WebFront` écrit à la main, indépendant de l'architecture. Les en-têtes
   des révisions épinglées de stdnet et stdexec sont installés à part (`include/webfront-deps/`) ; une cible du projet de
   même nom les remplace. Le port vcpkg (superposé) et la recette Conan, tenus dans `cmake/packaging/`, construisent le
   dépôt où ils se trouvent et vérifient les archives des dépendances par leur empreinte. Après leur installation, le projet
   consommateur se configure sans réseau. Les frontends système sont des composants ; CEF n'est pas dans le paquet.
2. **Empaquetage.** `webfront_package()` configure CPack, un installeur par système : paquet Debian, image disque macOS
   (glisser-déposer) et installeur NSIS. Il ne contient que ce que l'application installe. La signature est une commande
   fournie par l'application, exécutée sur l'exécutable (ou le bundle) mis en scène ; WebFront ne signe rien. Le profil
   AppArmor de WebKitGTK n'est empaqueté que si l'application déclare l'ABI 4.0 visée. Le runtime WebView2 est détecté ;
   son amorceur, s'il est fourni par l'application, est exécuté.
3. **SBOM.** `webfront_write_sbom()`, en CMake seul, énumère ce que la construction connaît, avec les licences que les
   sources déclarent, la bibliothèque standard, les moteurs web et les bibliothèques système déclarées.
4. **Mise à jour.** Composant facultatif hors du cœur (ADR-010). Signature **ECDSA P-256 / SHA-256** en DER, vérifiée par
   CNG, Security.framework ou la libcrypto d'OpenSSL ; aucune cryptographie n'est écrite par WebFront. La clé publique est
   celle de l'application. Le candidat est copié à côté de l'exécutable, la copie est vérifiée, l'ancien exécutable est
   conservé jusqu'à confirmation, et un état sur disque permet à `recover()` de réparer une interruption.

## Options écartées et motifs

- Générer le SBOM par un outil tiers : il ne connaît ni les révisions récupérées par CMake ni le verrou `wf`.
- Un outil d'empaquetage propre à WebFront : CPack et les outils de chaque plateforme existent.
- Dépendre de ports `stdnet`/`stdexec` des gestionnaires : leurs révisions ne seraient pas celles que WebFront teste.
- Ed25519 : CNG ne le fournit pas ; il aurait fallu une bibliothèque tierce ou une implémentation propre sous Windows.
- WiX/MSIX et paquet `.pkg` : outils absents des machines de construction par défaut ou identité de signature requise.
- RPM et AppImage : non vérifiés par la CI ; l'application peut ajouter les générateurs CPack qu'elle teste.

## Conséquences

- **Bénéfice :** paquets, installeurs et mise à jour sans clé, serveur ni outil propre à WebFront.
- **Limite :** sous Windows le remplacement est un appel `ReplaceFile` (il fonctionne pendant que l'ancien exécutable tourne),
  pas une primitive atomique : une coupure pendant l'appel demande que `recover()` soit lancé par autre chose que l'exécutable
  absent.
- **Limite :** une signature ne protège pas contre le retour à une ancienne version signée : la comparaison des versions
  est à l'application, comme le transport, la rotation et la révocation des clés.
- **Limite :** l'actualisation d'un bundle macOS entier ou d'une installation système n'est pas couverte.
- **Limite :** le SBOM n'analyse pas le binaire et ne conclut aucune licence.
- **Reste à l'application :** publication des ports dans un registre, identités de signature, notarisation, serveur et
  protocole de mise à jour.

## Prescriptions d'implémentation et de génération de code

- Que les révisions inscrites soient lues dans les sources qu'utilise la construction, jamais supposées d'après
  l'épinglage ; qu'une révision inconnue soit dite `NOASSERTION`.
- Qu'aucune documentation ne présente le SBOM comme une conformité.
- Que le port et la recette épinglent les révisions de `cmake/WebFrontDependencies.cmake` (cas `PackagePins`).
- Que tout état qu'une interruption de la mise à jour peut laisser soit réparé par `recover()` et testé.
- Que WebFront n'implémente aucune primitive cryptographique et n'embarque aucune clé.

## Sources et vérification

- [Guide](../DISTRIBUTION.md), [WebFrontInstall](../../cmake/WebFrontInstall.cmake),
  [WebFrontPackage](../../cmake/WebFrontPackage.cmake), [WebFrontSbom](../../cmake/WebFrontSbom.cmake),
  [Updater](../../include/webfront/components/update/Updater.hpp).
- Tests [CheckSbom](../../test/cmake/CheckSbom.cmake), [CheckInstalledPackage](../../test/cmake/CheckInstalledPackage.cmake),
  [CheckApplicationPackage](../../test/cmake/CheckApplicationPackage.cmake),
  [CheckLifeInstaller](../../test/cmake/CheckLifeInstaller.cmake), [UpdaterTests](../../test/unit/UpdaterTests.cpp) ; job
  `packages` (vcpkg, Conan) de `BuildAndTest.yml`.
