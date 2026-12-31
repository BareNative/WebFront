# ADR-007 : Choisir explicitement l’interface d’affichage et son cycle de vie

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-05-31 | Acceptée | Ambroise Leclerc | Décision initiale : abstraction générique du frontend et action de fin de session. | [4eac25f](https://github.com/ambroise-leclerc/WebFront/commit/4eac25f19ec5bc3bad1ec8cf86dab8e03d2d3b82) |
| 1.1 | 2026-07-22 | Acceptée | Ambroise Leclerc | Sélection explicite ; le navigateur système reste le défaut, indépendamment de CEF. | [9a7c566](https://github.com/ambroise-leclerc/WebFront/commit/9a7c56677de28862cae8f8689e3e27e0da5d1163) |
| 1.2 | 2026-10-16 | Acceptée | Ambroise Leclerc | Interface WebView2 facultative sous Windows. | [53058ad](https://github.com/ambroise-leclerc/WebFront/commit/53058ade9ae10f0eedbc62eb77a1b3b157b3b711) |
| 1.3 | 2026-10-17 | Acceptée | Ambroise Leclerc | Construction d’URL, sélection et contrat de frontend partagés. | [9013a75](https://github.com/ambroise-leclerc/WebFront/commit/9013a75d9e5c164795227789e7be196bfd48c8ea) |
| 1.4 | 2026-10-17 | Acceptée | Ambroise Leclerc | Configuration CMake centralisée et câblage commun des tests navigateur. | [121899e](https://github.com/ambroise-leclerc/WebFront/commit/121899ef12276e10e1c05d12e375ee6c8b7ea113) |
| 1.5 | 2026-10-18 | Acceptée | Ambroise Leclerc | Scénarios de cycle de vie communs aux frontends embarqués. | [a3ba113](https://github.com/ambroise-leclerc/WebFront/commit/a3ba1134b1f3ad03dc01f24fd59e2b47f47c3466) |
| 1.6 | 2026-10-18 | Acceptée | Ambroise Leclerc | Contrat d’interface d’affichage complété et couverture des échecs par mocks. | [99c3c57](https://github.com/ambroise-leclerc/WebFront/commit/99c3c576e22cc601f3e3a8f31436c30807b36ca7) |
| 1.7 | 2026-10-19 | Acceptée | Ambroise Leclerc | Interface WKWebView facultative sous macOS. | [93551a8](https://github.com/ambroise-leclerc/WebFront/commit/93551a88c31cbf4748b42013a066cf265a1c9034) |
| 1.8 | 2026-10-19 | Acceptée | Ambroise Leclerc | Interface WebKitGTK facultative sous Linux. | [e20203e](https://github.com/ambroise-leclerc/WebFront/commit/e20203ea88d79bd141a1b64d6fe0f987143d73ff) |
| 1.9 | 2026-10-19 | Acceptée | Ambroise Leclerc | Alias NativeWebViewFrontend avec sélection explicite par plateforme. | [7be859f](https://github.com/ambroise-leclerc/WebFront/commit/7be859f18957e770cc0db8382e7d9641689ba403) |
| 1.10 | 2026-10-20 | Acceptée | Ambroise Leclerc | WKWebView respecte les bundles agents LSUIElement ; les exécutables de test ne créent plus d’icônes Dock. | À renseigner après intégration. |
| 1.11 | 2026-11-09 | Acceptée | Ambroise Leclerc | Contrat facultatif `static UIExecutor uiExecutor()` : le thread d'interface d'un frontend, disponible pendant que `open()` fait tourner sa boucle (ADR-020, #462). Frontend `BrowserWithUILoopFrontend` : navigateur système avec boucle facultative. | Branche `462-ui-thread-executor` |
| 1.12 | 2026-11-13 | Acceptée | Ambroise Leclerc | Intégration dans une application hôte : contrats facultatifs `launch()`, `requestClose()` et `requiresMainThread` ; `BasicWF::start()`, `BasicWF::requestClose()` et `webfront::UIThread` (#567). | Branche `567-host-integration` |
| 1.13 | 2026-11-16 | Proposée | Ambroise Leclerc | Modes WebKitGTK développement par défaut et distribution exigeant le sandbox ; profil par exécutable généré pour le paquet applicatif, sans runtime (#596/#597). | Branche `596-jetson-native-launch` |
| 1.14 | 2026-12-05 | Proposée | Ambroise Leclerc | État initial, décoration et taille minimale de la fenêtre dans `WindowOptions`, appliqués par WebKitGTK et CEF seulement ; géométrie persistée, menus et zone de notification restent à faire (#764). | Branche `764-window-options` |
| 1.15 | 2026-12-06 | Proposée | Ambroise Leclerc | Contrat facultatif `static WindowControlRef windowControl()` : la fenêtre d'un frontend intégré, contrôlée sur son thread d'interface, publiée pendant `open()`. Les options d'état de la version 1.14 sont appliquées par les quatre moteurs ; `alwaysOnTop`, `rememberAs` (géométrie persistée de la première fenêtre) et `stateDirectory` s'y ajoutent. Les limites par moteur sont dans `docs/FRONTENDS.md` ; les fenêtres secondaires ne sont ni mémorisées ni contrôlées (#764). | Branche `764-window-services` |
| 1.16 | 2026-12-06 | Acceptée | Ambroise Leclerc | Acceptation des révisions 1.13 à 1.15. Contrat facultatif `static WindowControlRef windowControl(page)` : la fenêtre secondaire qui montre `page` (`notOpen` avant son ouverture, `closed` après), mémorisée par `WindowOptions::rememberAs` comme la première ; raccourcis globaux et zone de notification Linux dans `WindowControl` (#764). | Branches `764-secondary-window-control`, `764-global-shortcuts`, `764-linux-tray-cef-menu` |
| 1.17 | 2026-12-18 | Proposée | Ambroise Leclerc | La cible est nommée en un seul endroit (`Platform.hpp`) : Android et iOS, que le compilateur prend pour un Linux et un Darwin, ne sélectionnent plus les adaptateurs de bureau ni les commandes du système ; `NativeWebViewFrontend` y reste déclaré et échoue avec un diagnostic qui nomme la plateforme. En compilation croisée, la détection automatique ne se fie pas au pkg-config de la machine de construction (#1101). | Branche `1101-mobile-platform-guards` |
| 1.18 | 2026-12-18 | Proposée | Ambroise Leclerc | Interface `UIKitWKWebViewFrontend` facultative sous iOS et iPadOS (#1093) : choisie par `webfront_link_uikit()`, directe seulement, qui ne fait tourner ni ne ferme aucune boucle (`open()` rend la main une fois la vue attachée, `action` `keepServerRunning`). Elle n'est pas l'alias `NativeWebViewFrontend`, qui reste à lever sur mobile. | Branche `1093-uikit-frontend` |
| 1.19 | 2026-12-19 | Proposée | Ambroise Leclerc | Interface `AndroidWebViewFrontend` facultative sous Android (#1083, #1084) : choisie par `webfront_link_android_webview()` (ou la définition `WEBFRONT_EMBED_ANDROID_WEBVIEW` avec le paquet Prefab), directe seulement, qui ne fait tourner ni ne ferme aucune boucle ; `NativeWindowKind::android` publie la vue. JNI tient dans `AndroidJni.hpp` ; la page d'une vue est `AndroidSession.hpp`, sans JNI, testée sur un hôte simulé. Elle n'est pas l'alias `NativeWebViewFrontend`. | Branche `1083-android-frontend` |
| 1.20 | 2026-12-20 | Proposée | Ambroise Leclerc | Cycle de vie Android (#1085) : `AndroidWebViewFrontend::observeLifecycle` (`AndroidLifecycle` : arrière-plan, premier plan, mémoire, destruction), la destruction de l'`Activity` ferme la page comme une connexion perdue et l'`Activity` suivante montre une nouvelle `UI`, un WebView dont le processus de rendu a fini est remplacé, et la fin du processus laisse l'application rattacher son état. Section « Cycle de vie Android » de l'ADR-006. | Branche `1085-android-lifecycle` |
| 1.21 | 2026-12-20 | Proposée | Ambroise Leclerc | Comportements web Android (#1086) : dialogues de script décidés par la session native (cadres de l'application seulement, `ViewOptions::answerScriptDialog` comme ailleurs) et montrés par l'hôte, sélecteur de fichiers, téléchargements des ressources de l'application, retour (`WebFrontView.goBack()`), marges des barres système et du clavier ; caméra, micro et position refusés ; `AndroidWebViewFrontend::windowControl()` répond `unsupported` (le service de fenêtre, ADR-020, est absent d'un téléphone). |
| 1.22 | 2026-12-20 | Proposée | Ambroise Leclerc | Exemples et guide Android (#1089) : `examples/android/` (Hello World, et le Game of Life embarqué quand `wf embed` a généré son interface) construit depuis l'AAR seul, `RunAndroidExamples.sh` ; le MCP de l'application (ADR-030) et le mode code (ADR-032) ne sont pas offerts sur Android : le premier demande un écouteur en boucle locale que le mode direct n'ouvre pas, le second une vue Worker isolée non qualifiée sur le WebView Android. |
| 1.23 | 2026-12-20 | Proposée | Ambroise Leclerc | Messages `ArrayBuffer` d'Android (#1079) : `DirectBridge::postedBinary` et `channelScriptOverBinaryPort` portent les octets du pont tels quels (trame : opération, numéro de connexion sur 4 octets, charge), le WebView qui a `WEB_MESSAGE_ARRAY_BUFFER` les utilise, les autres gardent les chaînes ; la session répond sous la forme reçue. WebKitGTK et iOS gardent le protocole texte, inchangé. |
| 1.24 | 2026-12-31 | Proposée | Ambroise Leclerc | `WebFrontConfig::deferFrontend` : l'initialisation du frontend attend le premier `show()` ou `start()`, avant le démarrage du serveur ; une application avec fenêtre sert sans elle avec `run()`, sur le même type. Contrat facultatif `initializesFirst` pour CEF, dont les processus enfants relancent le programme (#1359). | Branche `1359-serve-without-window` |
| 1.25 | 2026-12-31 | Proposée | Ambroise Leclerc | `WebView2Frontend::initialize()` cherche le runtime Evergreen, sans apartment COM ni processus, et signale un moteur non compilé, comme les autres moteurs natifs : `NativeOrBrowserFrontend` se replie aussi sous Windows, et `show()` échoue avant le démarrage du serveur (#1359). | Branche `1359-webview2-runtime-check` |
| 1.26 | 2026-12-31 | Proposée | Ambroise Leclerc | Interface `HeadlessFrontend` : n'ouvre rien, affiche l'adresse servie et attend `requestClose()` ; utilisable comme repli de `NativeOrBrowserFrontendFor`. L'adresse affichée reste celle de la boucle locale : l'exposition au réseau demande sa propre décision (#498). | Branche `498-headless-frontend` |

## État et chronologie

**Acceptée jusqu’à 1.16** (révisions 1.13 à 1.16 acceptées le 2026-12-06). Décision initiale : **2026-05-31** (version 1.0).
Révisions 1.17 à 1.24 **proposées** les **2026-12-18**, **2026-12-19**, **2026-12-20** et **2026-12-31**.
Le présent texte expose la décision en vigueur ; le tableau retrace ses états antérieurs.

## Contexte

L’interface peut s’ouvrir dans le navigateur système ou une fenêtre intégrée. Qu’un moteur
soit disponible n’implique pas qu’il soit choisi : chacun impose ses contraintes de thread,
d’initialisation, de fermeture et de déploiement.

## Décision

Le concept `frontend::FrontendType` définit l’adaptateur ; `BasicWF` reçoit le frontend en
paramètre.
`webfront::WebFront` utilise toujours le navigateur système. Les options d’intégration rendent
CEF, WebView2, WKWebView ou WebKitGTK disponibles sans changer ce choix par défaut.

`WebFrontWithFrontend<T>` sélectionne un adaptateur. L’alias optionnel `NativeWebViewFrontend`
désigne WebView2 sous Windows, WKWebView sous macOS et WebKitGTK sous Linux. Il exige l’option
du moteur correspondant ; il ne garantit pas un rendu identique entre moteurs.

Que l’initialisation précède la mise en écoute ; si elle lève, une nouvelle tentative reste
possible.
Pour les moteurs embarqués, construire et ouvrir sur le thread principal, selon les exigences
du toolkit (notamment COM compatible STA pour WebView2). `open()` s’exécute chez l’appelant,
avec le serveur sur un thread distinct. `Action::closeServerAfterOpen` entraîne l’arrêt et la
jonction après fermeture ; `keepServerRunning` laisse le serveur actif au retour. Si l’ouverture
lève, `show()`/`openAndRun()` arrêtent et joignent avant de relancer l’exception d’origine.

Le constructeur de l'application initialise le frontend, et rapporte ainsi un moteur ou un affichage
inutilisable. `WebFrontConfig::deferFrontend` reporte cette initialisation au premier `show()` ou `start()`,
avant le démarrage du serveur : l'application peut servir avec `run()` sans session graphique, et le peut
encore après un échec de l'initialisation (#1359). Ce n'est pas le défaut, car le repli par `try`/`catch` autour
de la construction en dépend. CEF reste initialisé par le constructeur (`initializesFirst`) : ses processus
enfants relancent le programme et doivent s'arrêter là, avant d'ouvrir le port.

Pour WebKitGTK, le mode de compilation est explicite et indépendant de Debug/Release.
Le développement, mode par défaut, désactive le sandbox WebKit pour permettre fenêtres
natives et tests Jasmine sans préparation du système. La configuration et le lancement
l'annoncent (logger filtrable au lancement). L'opt-out est limité à la création du
contexte WebKit, puis l'environnement est restauré avant les callbacks ou le repli
navigateur. Les politiques nomment deux spécialisations de frontend distinctes ;
leur mélange dans un processus est refusé. `WEBFRONT_DISTRIBUTION=ON` ou `webfront_use_distribution(cible)` exige
le sandbox ; une variable d'environnement ne peut pas affaiblir ce choix. Une
configuration contradictoire ou un refus de l'espace utilisateur lève avant que WebKit
n'abandonne le processus. `WEBFRONT_REQUIRE_WEBKIT_SANDBOX=1` garde ce comportement
strict en développement. Le paquet peut intégrer l'autorisation AppArmor de son seul
exécutable installé, générée par `webfront_generate_webkitgtk_profile`. La bibliothèque
ne charge aucune politique à l'exécution et n'ajoute aucun runtime. La validation de
distribution doit exercer le paquet installé avec le sandbox actif ; les tests de
développement ne prouvent pas cette isolation (voir [WebKitGTK](../WEBKITGTK.md)).

Une application hôte qui conserve sa boucle ne cède pas son thread à `show()` (#567). Trois
contrats facultatifs le permettent. `launch()` ouvre l’interface et rend la main : seul un
frontend sans boucle de fenêtre l’offre (navigateur système), et `BasicWF::start()` l’exige à la
compilation. `requestClose()` demande, depuis tout thread, la fin de la session que `open()`
exécute, comme si l’utilisateur fermait la fenêtre ; il renvoie faux si rien n’est ouvert et ne
mémorise pas la demande. `requiresMainThread` déclare qu’`open()` appartient au thread principal
(WKWebView, WebKitGTK, CEF, et la boucle du navigateur système sous macOS). `webfront::UIThread`
possède le thread secondaire d’une application : il la construit, l’affiche, la ferme et la
détruit après jonction, et refuse à la compilation un frontend du thread principal ou sans
`requestClose()`. Le thread serveur reste distinct du thread d’interface dans tous les cas.

Sous macOS, WKWebView respecte `LSUIElement=true` du bundle hôte : la session utilise
la politique d’activation Accessory et conserve une fenêtre sans icône Dock ni barre de
menus applicative. Un hôte ordinaire garde la politique Regular. La politique antérieure
est restaurée à la fermeture. Les tests WKWebView sont des bundles agents identifiés,
afin d’éviter l’accumulation d’icônes d’exécutables anonymes au fil de CTest.

Que la construction des URL, les choix CMake et les scénarios de cycle de vie soient partagés.
Un frontend indisponible reste déclaré et échoue avec un diagnostic indiquant l’option requise.

La sélection d’un frontend, l’ouverture d’une fenêtre et le lancement d’une commande du système
se décident sur la cible nommée par `Platform.hpp` (`WEBFRONT_TARGET_*`), jamais sur les macros du
compilateur : Android définit `__linux__` et iOS `__APPLE__`, sans avoir ni les toolkits ni les
commandes des postes de travail. Sur ces deux systèmes, aucun adaptateur de bureau n’est
sélectionné, `NativeWebViewFrontend` reste déclaré et échoue avec un diagnostic qui nomme la
plateforme, et `DefaultBrowserFrontend` échoue de même sans lancer de commande. Leurs frontends
propres relèvent de l’[ADR-017](ADR-017-acces-direct-aux-frontends.md). La détection automatique
du moteur natif ne se fie pas, en compilation croisée, au pkg-config de la machine de construction
([CROSS_COMPILING](../CROSS_COMPILING.md)).

## Options écartées et motifs

- Choisir automatiquement CEF quand il est compilé : ancienne ambiguïté corrigée en faveur
  d’une sélection explicite.
- Masquer toutes les différences de moteurs : impossible pour runtime, toolkit, rendu et
  politiques de navigation ; documenter les capacités par adaptateur.
- Déplacer `show()` dans un thread quelconque, ou répartir automatiquement vers le thread
  principal : AppKit et GTK l’interdisent ; l’hôte inverse alors les rôles (interface sur le
  thread principal, travail de l’hôte ailleurs) et le refus est un diagnostic explicite.
- Mémoriser une demande de fermeture antérieure à la fenêtre dans chaque adaptateur : l’appelant
  qui doit conclure répète la demande jusqu’au retour de `show()` (`UIThread::stop()`).
- Dupliquer les règles d’URL et les tests dans chaque moteur : crée des dérives, remplacées
  par les utilitaires et scénarios partagés.

## Conséquences

- **Bénéfice :** démarrage léger et choix d’affichage indépendant du serveur et du bridge.
- **Coût accepté :** matrice de moteurs, runtimes et plateformes à maintenir.
- **Risque :** blocage ou fuite lors d’une ouverture ratée ; contrat d’arrêt commun, mocks
  de défaillance et tests de cycle de vie avec limites de temps.

## Prescriptions d’implémentation et de génération de code

- Que soient respectés `FrontendType`, les actions et les surcharges d’ouverture ; que celle
  recevant `ContentPolicy` prévale lorsqu’un adaptateur doit appliquer cette politique.
- Que `detail::applicationUrl()` détermine l’adresse, le port et la référence de page.
- Qu’aucun téléchargement de moteur ni environnement d’exécution obligatoire ne grève le
  parcours par défaut.
- Tester `WEBFRONT_TARGET_*` (`Platform.hpp`) et non `__linux__`, `__APPLE__` ou `_WIN32` dans le code qui
  choisit un frontend, ouvre une fenêtre ou lance une commande du système ; les cas `MobilePlatformGuards`
  échouent sinon.
- Ajouter les scénarios partagés de fermeture/échec lors d’un nouveau frontend et documenter
  les contraintes de plateforme sans annoncer une vérification non effectuée.


## Sources et vérification

- [Intégration dans une application hôte](../HOST_INTEGRATION.md).
- [Contrat](../FRONTENDS.md), [concept](../../include/webfront/frontend/Frontend.hpp),
  [configuration](../../cmake/Frontends.cmake).
- Tests : [FrontendContractTests](../../test/unit/FrontendContractTests.cpp),
  [frontend scenarios](../../test/cmake/frontends/CMakeLists.txt), [webtest](../../test/web/CMakeLists.txt).
- Voir [ADR-008](ADR-008-contenu-de-confiance-et-origines.md).
