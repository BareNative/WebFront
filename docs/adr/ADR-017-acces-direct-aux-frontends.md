# ADR-017 : Accéder aux frontends par leur API directe sans détrôner le chemin HTML

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-10-25 | Proposée | Ambroise Leclerc | Décision initiale (#363) : transport direct facultatif par adaptateur, format de l'ADR-003 inchangé, HTML normatif ; mesures WebKitGTK, WebView2 (tampon partagé) et WKWebView, contraintes des API publiques Cocoa, évaluation du défaut par plateforme et correction de deux coûts du chemin chaud du bridge. | À renseigner après intégration. |
| 1.1 | 2026-10-25 | Proposée | Ambroise Leclerc | Distingue disponibilité du chemin HTML et défaut par plateforme, précise les règles réseau mobiles par version et renouvelle les mesures Linux avec la passe CI Release dédiée. | À renseigner après intégration. |
| 1.2 | 2026-12-08 | Proposée | Ambroise Leclerc | Capacité facultative d'images partagées sous WebKitGTK (#827) : mémoire anonyme scellée écrite par l'hôte, lue par une extension du processus web ; le bridge reste le porteur des messages et le repli. | À renseigner après intégration. |
| 1.3 | 2026-12-18 | Proposée | Ambroise Leclerc | Critère 1 réalisé (#1103) : `WebLink` ne connaît plus qu'une interface de transport (`weblink::Transport`), dont le WebSocket est une implémentation et le canal de messages d'une vue (`weblink::ChannelTransport`) une autre ; `BasicWF::attachTransport` relie une page par un tel canal ; `WebFront.js` prend le canal que l'adaptateur a défini avant tout script, sinon ouvre un WebSocket. Aucun frontend n'emploie encore ce chemin. | Branche `1103-transport-interface` |
| 1.4 | 2026-12-18 | Proposée | Ambroise Leclerc | Ressources directes (#1104) : `WebFrontConfig::directView` fait charger les pages par le schéma de l'origine directe `webfront://app`, que l'adaptateur sert depuis le serveur de l'application par une connexion interne au processus ; `WebFrontConfig::listen` à faux n'ouvre plus aucune socket d'écoute. Premier adaptateur : WebKitGTK. Une vue directe n'a pas encore de pont. | Branche `1104-direct-resources` |
| 1.5 | 2026-12-18 | Proposée | Ambroise Leclerc | Premier transport direct (#1105) : le pont d'une vue directe WebKitGTK passe par un gestionnaire de messages avec réponse, dont le nom est un secret du lancement remis au seul document principal de l'origine directe. Mesure du transport complet : il n'est pas plus rapide que le WebSocket sur ce moteur, et plus lent dès 1 Kio. Le chemin HTML reste le défaut de WebKitGTK. La suite Jasmine partagée ne passe pas encore par ce canal. | Branche `1105-webkitgtk-direct-transport` |
| 1.6 | 2026-12-24 | Proposée | Ambroise Leclerc | Point sur les critères (#1134) : 1 et 4 remplis, 2 et 3 en partie. La décision reste « Proposée » ; la section « Ce qui manque pour l'accepter » le détaille. | Branche `1134-ios-decisions` |
| 1.7 | 2026-12-24 | Proposée | Ambroise Leclerc | Critère 2 rempli (#1105) : la suite Jasmine partagée passe dans le document principal d'une vue directe WebKitGTK sans socket. Les specs qui supposent une socket, un cadre relié ou une page HTTP sont exclues nommément, chacune avec sa raison. | Branche `1105-direct-jasmine` |
| 1.8 | 2026-12-24 | Proposée | Ambroise Leclerc | Mesures CEF (#1105) : le canal de messages entre processus porte des chaînes ou des octets, 1,2 à 2,6 fois plus vite que le chemin HTML avant codec et changement de thread. Le défaut de CEF reste HTML. | Branche `1105-cef-transport` |

## État et chronologie

**Proposée** le **2026-10-24**, mise à jour le **2026-10-25** (issue #363) ; critère 1 rempli le **2026-12-18** (#1103). Cette décision prépare l'ajout de nouveaux frontends, notamment Android,
iOS et d'autres plateformes mobiles. Elle ne modifie ni l'API publique ni le format binaire : le seul code livré est
un benchmark, la correction de deux coûts qu'il a révélés dans le chemin HTML et, depuis la version 1.3, l'interface de
transport qu'aucun frontend n'emploie encore. Elle passera à « Acceptée » quand
les critères de la section dédiée seront démontrés.

## Contexte

Aujourd'hui, tous les frontends suivent le même chemin : le serveur embarqué sert la page par HTTP sur la boucle
locale, puis `WebFront.js` ouvre un WebSocket vers ce même serveur et y échange les messages binaires de
l'[ADR-003](ADR-003-protocole-binaire-et-bornes.md). Les adaptateurs de l'[ADR-007](ADR-007-frontends-explicites.md)
(CEF, WebView2, WKWebView, WebKitGTK) n'ouvrent qu'une fenêtre sur une URL `http://127.0.0.1:<port>/`.

Ce chemin HTML est le cœur de WebFront et doit le rester :

- c'est le seul qui fonctionne avec un navigateur quelconque, local ou distant, sans code propre au moteur ;
- l'évolution visée est de supporter des micro-contrôleurs très légers qui servent leur interface à un navigateur
  distant (téléphone, poste) : aucun frontend local n'y est envisageable, seul le HTML servi par HTTP/WebSocket existe ;
- le navigateur système, défaut de `webfront::WebFront`, n'offre aucune autre voie.

Les moteurs embarqués offrent pourtant tous une API directe, qui ne passe ni par un socket ni par HTTP :

| Moteur | Ressources | JavaScript → natif (avec réponse) | Natif → JavaScript |
| --- | --- | --- | --- |
| WebKitGTK 6.0 | `webkit_web_context_register_uri_scheme` | message handler avec réponse (2.40+) | `webkit_web_view_evaluate_javascript` |
| WKWebView (macOS, iOS) | `WKURLSchemeHandler` | `WKScriptMessageHandlerWithReply` (macOS 11, iOS 14) | `evaluateJavaScript`, `callAsyncJavaScript` |
| WebView2 | `SetVirtualHostNameToFolderMapping`, `WebResourceRequested` | `chrome.webview.postMessage`, `WebMessageReceived` | `PostWebMessageAsJson`/`AsString`, `ExecuteScriptAsync` |
| CEF | `CefSchemeHandlerFactory` | `CefMessageRouter`, messages de processus | `ExecuteJavaScript`, messages de processus |
| Android WebView | `WebViewAssetLoader`, `shouldInterceptRequest` | `WebViewCompat.addWebMessageListener` | `postWebMessage`, `evaluateJavascript` |

Sur mobile, un serveur local n'est pas aisé :

- Les règles de HTTP en clair dépendent de la version du système et de la cible : Android désactive ce trafic par
  défaut pour les applications ciblant l'API 28 ou plus, mais Android 17 (API 37) ajoute une configuration implicite
  autorisant la boucle locale lorsqu'aucune configuration ne la vise explicitement. Sur iOS 10 à 16, ATS autorise les
  connexions aux adresses IP sans exception ; à partir d'iOS 17, une exception ATS est nécessaire pour ces adresses
  (`NSAllowsLocalNetworking` ou une exception ciblée dans `NSExceptionDomains`). Ce n'est donc pas une interdiction
  universelle du serveur local ; le prototype devra qualifier les versions prises en charge (sources en fin d'ADR).
  Voir aussi [WKWEBVIEW](../WKWEBVIEW.md#bundles-and-local-networking) ; ces mesures macOS ne prouvent pas le comportement iOS.
- Le système suspend l'application en arrière-plan : les sockets d'écoute et les connexions ne survivent pas
  forcément au retour au premier plan, et le cycle de vie du serveur se distingue alors de celui de la vue.
- Un port de la boucle locale est accessible à toute autre application du même appareil. Le contrôle d'origine de
  l'[ADR-008](ADR-008-contenu-de-confiance-et-origines.md) filtre les navigateurs, pas un processus natif qui forge
  l'en-tête `Origin` : sur un appareil partagé entre applications, un canal propre à la vue réduit cette exposition.

## Mesures (WebKitGTK, WebView2 et WKWebView, 2026-10-24/25)

Le benchmark `test/web/WebKitGTKTransportBenchmark.cpp`, cible manuelle
`webkitgtk_transport_benchmark`, ouvre une seule fenêtre WebKitGTK servie par WebFront et exécute les mêmes
échos de chaînes par les deux chemins (`test/web/transport-benchmark.html`) :

- **HTML** : `webFront.cppFunction("echo")` pour JavaScript → C++, `ui.jsFunctionSender<std::string>` pour
  C++ → JavaScript, chaque appel attendant le précédent ;
- **direct** : un message handler avec réponse (`window.webkit.messageHandlers.wfecho.postMessage`) et
  `webkit_web_view_evaluate_javascript`, enregistrés par le benchmark sur la vue de l'adaptateur avant la navigation ;
- « concurrent » : 64 appels JavaScript → C++ en vol, ce qui mesure le débit plutôt qu'un aller-retour.

Chaque valeur est la médiane, sur 5 exécutions précédées d'un échauffement, du temps moyen par appel, puis la médiane
de trois lancements du programme (`ctest -R WebKitGTKTransportBenchmark` trois fois, en conservant chaque rapport JSON).
Machine : AMD Ryzen 9 3900X (24 threads), Ubuntu 26.04.1 LTS, Linux 7.0.0-38-generic, GCC 16.1 en Release
sans couverture, WebKitGTK 2.52.6, Xvfb avec rendu logiciel (`GSK_RENDERER=cairo`). La page partagée utilise les mêmes
8000 appels par lot (800 à 32 Kio) que Windows. La résolution de `performance.now()` de WebKit est d'environ une
milliseconde ; le lot le plus court de chaque lancement a duré de 86 à 96 ms.
Les [trois rapports bruts et leur médiane](../benchmarks/linux-webkitgtk-2026-10-25.json) sont conservés avec la configuration.
Ces mesures remplacent celles du 2026-10-24, réalisées avec 1000 appels (200 à 32 Kio) et des lots trop courts de 12 à 17 ms.

| Sens | Mode | Octets | Appels | HTML (µs/appel) | Direct (µs/appel) | HTML/direct |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| JS → C++ | séquentiel | 16 | 8000 | 125,8 | 86,9 | 1,4 |
| JS → C++ | concurrent | 16 | 8000 | 26,5 | 12,0 | 2,2 |
| C++ → JS | séquentiel | 16 | 8000 | 131,6 | 69,8 | 1,9 |
| JS → C++ | séquentiel | 1024 | 8000 | 139,5 | 92,5 | 1,5 |
| JS → C++ | concurrent | 1024 | 8000 | 33,6 | 17,0 | 2,0 |
| C++ → JS | séquentiel | 1024 | 8000 | 153,6 | 74,8 | 2,1 |
| JS → C++ | séquentiel | 32768 | 800 | 703,8 | 401,2 | 1,8 |
| JS → C++ | concurrent | 32768 | 800 | 293,8 | 126,2 | 2,3 |
| C++ → JS | séquentiel | 32768 | 800 | 731,5 | 367,5 | 2,0 |

Le premier appel possible survient de 7 à 8 ms après le début de la navigation par le bridge (connexion WebSocket
établie à 7 ms), de 6 à 7 ms par le canal direct. Dans les deux cas la page elle-même vient du serveur HTTP : ce
chiffre ne mesure pas un démarrage sans serveur, que seul un schéma de ressources natif permettrait.

Lecture :

- Le chemin HTML ajoute de 39 à 79 µs par aller-retour séquentiel jusqu'à 1 Kio (302 à 364 µs à 32 Kio) et divise
  le débit concurrent par 2,0 à 2,3. Pour une
  interface (une image à 60 Hz dure 16,7 ms), les deux chemins tiennent largement le budget : **la performance seule
  ne justifie pas d'abandonner le HTML sur poste de travail**. Le canal direct se justifie par les contraintes de
  plateforme et d'exposition ci-dessus, et pour des flux à haut débit.
- L'écart mesuré majore le gain d'un futur transport direct : le benchmark répond sur le thread GTK, sans le codec
  de l'ADR-003 ni le passage au contexte d'exécution du serveur qu'un vrai transport ajoutera. Ces deux coûts sont à
  mesurer avec le même benchmark lors de l'implémentation.
- Le benchmark a révélé deux coûts dans le chemin chaud du bridge, corrigés avec des tests de régression : chaque
  encodage de paramètre écrivait sur `std::cout` (`Messages.hpp`), et `Frame::addBuffer` formatait un dump
  hexadécimal de chaque tampon envoyé avant que `log::debug()` ne teste le niveau (21,7 Mo alloués pour un tampon de
  1 Mio). Lors des mesures initiales du 2026-10-24, avant correction, l'écho de 32 Kio coûtait 2380 µs (JS → C++) et 2528 µs (C++ → JS) par le chemin HTML,
  soit 6 fois le chemin direct.
- Non mesurés dans ce tableau : CEF, WKWebView, Android et iOS. Aucune extrapolation n'est faite ; leurs mesures sont
  présentées séparément ci-dessous. Les mesures WebView2 ci-dessous montrent qu'on ne peut pas extrapoler d'un moteur à l'autre.

### Mesures WebView2 (Windows)

`test/web/WebView2TransportBenchmark.cpp` (cible manuelle `webview2_transport_benchmark`) exécute la même page
dans une fenêtre WebView2, avec les mêmes échos. Le canal direct est enregistré sur le navigateur de l'adaptateur avant la
navigation (observateur interne `Session::viewReady`) :

- **direct** (chaînes) : `chrome.webview.postMessage` / `WebMessageReceived` / `PostWebMessageAsString` pour
  JavaScript → C++ (WebView2 n'a pas de réponse par appel : l'appel porte un identifiant) et `ExecuteScript` pour C++ → JavaScript ;
- **partagé** (octets) : un `ICoreWebView2SharedBuffer` de 128 Kio partagé avec la page (`PostSharedBufferToScript`),
  une moitié écrite par JavaScript, l'autre par C++ ; les messages ne disent que quelle moitié est prête. Séquentiel
  seulement : le tampon n'a qu'un propriétaire à la fois. Chaque côté vérifie tous les octets reçus.

Machine : CurmudgeonWindows, Windows 11 (10.0.22631), MSVC, Release, WebView2 Evergreen 155.0.4283.62, SDK 1.0.3537.50.
Même méthode : médiane de 5 exécutions, puis médiane de trois lancements du programme ; le lot le plus court a duré
82 à 86 ms.

| Sens | Mode | Octets | Appels | HTML (µs/appel) | Direct, chaînes | HTML/direct | Partagé | HTML/partagé |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| JS → C++ | séquentiel | 16 | 8000 | 180 | 91 | 2,0 | 92 | 2,0 |
| JS → C++ | concurrent | 16 | 8000 | 51 | 12 | 4,3 | — | — |
| C++ → JS | séquentiel | 16 | 8000 | 178 | 225 | 0,8 | 87 | 2,0 |
| JS → C++ | séquentiel | 1024 | 8000 | 192 | 106 | 1,8 | 94 | 2,0 |
| JS → C++ | concurrent | 1024 | 8000 | 52 | 21 | 2,5 | — | — |
| C++ → JS | séquentiel | 1024 | 8000 | 191 | 246 | 0,8 | 87 | 2,2 |
| JS → C++ | séquentiel | 32768 | 800 | 651 | 953 | 0,7 | 112 | 5,8 |
| JS → C++ | concurrent | 32768 | 800 | 344 | 484 | 0,7 | — | — |
| C++ → JS | séquentiel | 32768 | 800 | 672 | 1210 | 0,6 | 106 | 6,3 |

Le premier appel possible survient 90 à 109 ms après le début de la navigation par le bridge (connexion prête à 89 à
108 ms), 83 à 98 ms par le canal direct : ici encore la page vient du serveur HTTP.

Lecture :

- Sous WebView2, le canal de messages en chaînes **n'est pas plus rapide que le HTML** dès que les messages grossissent
  (JSON/UTF-16 aux deux extrémités, 1,4 à 1,8 fois plus lent à 32 Kio) ni pour C++ → JavaScript
  (`ExecuteScript` réanalyse un script à chaque appel). Il ne gagne que pour les petits appels JavaScript → C++
  (un facteur 2) et en débit concurrent de petits messages (2,5 à 4,3).
- Seul le tampon partagé, qui évite toute conversion par une chaîne, est partout plus rapide et presque indépendant de
  la taille (de 87 à 112 µs de 16 octets à 32 Kio), soit 2 fois le HTML pour les petits messages et 6 fois à 32 Kio. Un
  transport direct WebView2 doit donc être conçu autour de lui, pas autour de `PostWebMessageAsString`. Ce
  benchmark mesure l'échange d'octets, pas encore le codec ni le changement de thread (voir la lecture WebKitGTK).
- À l'inverse, WebKitGTK gagne même avec des chaînes. Le gain d'un canal direct dépend donc du moteur, de la
  forme du canal et de la taille, et se mesure par adaptateur.

### Mesures WKWebView (macOS, 2026-10-25)

`WKWebViewTransportBenchmark` ouvre la même page et le même adaptateur AppKit que la suite Jasmine, dans un bundle
agent. Machine : Apple M2, 16 Gio, macOS 27.0.1 (26A434), WebKit système 22625.1.29.11.28, SDK 27.0, Clang 21.1.8,
Release. La charge des autres applications du poste n'est pas contrôlée ; aucune compilation ni autre suite CTest ne
tourne pendant les mesures. Ce n'est pas une comparaison de machines avec les chiffres Linux ou Windows.

Les appels et tailles sont ceux de la page commune (8000 appels à 16 octets et 1 Kio, 800 à 32 Kio, concurrence 64).
Chaque chiffre est la médiane de trois lancements, chacun prenant la médiane de cinq séries après échauffement :

- **direct** : `WKScriptMessageHandlerWithReply` pour JavaScript → C++, `evaluateJavaScript` pour C++ → JavaScript ;
- **callAsync** : C++ → JavaScript avec arguments Foundation séparés du corps de fonction, dans `pageWorld` ;
- **base64** : les mêmes octets codés/décodés à chaque appel dans les deux sens (`btoa`/`atob` côté JS,
  `NSData` côté C++), transportés par un handler avec réponse ou par `callAsyncJavaScript`.

Les rapports JSON bruts et leurs médianes sont conservés dans
[wkwebview-transport-2026-10-25.json](../benchmarks/wkwebview-transport-2026-10-25.json).
La base64 est donc incluse dans sa colonne, mais le codec de l'ADR-003 et le changement de thread restent exclus des
trois chemins natifs. Les échos de chaînes sont ASCII ; la sonde séparée vérifie aussi les 256 valeurs d'octet en base64.

| Sens | Mode | Octets | Appels | HTML (µs/appel) | Direct | callAsync | Base64 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| JS → C++ | séquentiel | 16 | 8000 | 134,1 | 61,8 | — | 62,6 |
| JS → C++ | concurrent | 16 | 8000 | 34,4 | 6,0 | — | 6,6 |
| C++ → JS | séquentiel | 16 | 8000 | 135,3 | 45,3 | 61,5 | 66,1 |
| JS → C++ | séquentiel | 1024 | 8000 | 155,2 | 72,8 | — | 86,4 |
| JS → C++ | concurrent | 1024 | 8000 | 38,1 | 8,1 | — | 16,4 |
| C++ → JS | séquentiel | 1024 | 8000 | 151,7 | 54,9 | 73,0 | 86,3 |
| JS → C++ | séquentiel | 32768 | 800 | 337,5 | 106,2 | — | 387,5 |
| JS → C++ | concurrent | 32768 | 800 | 108,8 | 23,8 | — | 226,2 |
| C++ → JS | séquentiel | 32768 | 800 | 334,1 | 85,5 | 103,5 | 392,7 |

Les lots les plus courts durent 17 à 59 ms : avec une horloge JS d'environ 1 ms, l'incertitude de quantification peut
atteindre 6 % sur les lots concurrents de 32 Kio. Le premier lancement a duré 157 s, les suivants 76 et 81 s ; certains
chemins ont fortement varié (C++ → JS HTML à 16 octets : 135 à 791 µs). Les trois rapports et les minima/maxima par
chemin sont conservés, sans écarter le premier. Ces médianes sont indicatives ; une décision de transport exige des
mesures du transport complet sur un poste à charge contrôlée.

Lecture :

- Les chaînes natives gagnent dans les deux sens sur cette machine. `callAsyncJavaScript` est ici plus lent
  qu'`evaluateJavaScript` ; son intérêt est le passage d'arguments et l'attente des Promises, pas un gain garanti.
- La base64 conserve un gain pour les petits messages, mais l'efface à 32 Kio : environ 15 % de plus que le HTML
  en JavaScript → C++ séquentiel, 18 % en C++ → JavaScript et 2,1 fois le temps par appel en concurrent. Comparer
  seulement les chaînes natives ferait donc recommander à tort un défaut direct pour les flux binaires importants.
- La première réponse intervient en médiane 18 ms après le début de navigation par le HTML (bridge prêt à 17 ms)
  et 8 ms par le handler natif. La page est toujours servie en HTTP : aucun démarrage sans serveur n'est mesuré.
- **macOS reste par défaut en HTTP/WebSocket.** Un transport direct WKWebView peut servir les besoins mobiles ou de
  petits messages, mais doit d'abord porter le format existant, traiter l'enveloppe d'octets et passer la suite entière.
  Ces chiffres ne prouvent ni le fonctionnement ni les performances d'iOS.

### Contraintes des API publiques WKWebView (macOS et iOS)

`WKWebViewTransportContracts` vérifie les réponses Unicode (y compris NUL), les rejets natifs, le rejet d'une réponse
abandonnée, les exceptions et échos incorrects côté JavaScript, l'attente d'une Promise par `callAsyncJavaScript`,
et le refus des appels depuis des sous-cadres de même origine ou d'origine opaque. Ce sont des sondes d'API,
pas encore une implémentation du transport de l'ADR-003. L'examen des API Apple impose les précisions suivantes :

- **Porteur de messages.** Les types documentés pour le corps d'un `WKScriptMessage`, ses réponses et les arguments de
  `callAsyncJavaScript` sont des valeurs Foundation (chaînes, nombres, dates, tableaux, dictionnaires et null).
  `NSData`/`ArrayBuffer` et un tampon partagé analogue à WebView2 ne font pas partie de ce contrat public. Le premier
  transport WKWebView doit donc porter les octets de l'ADR-003 en **base64**, dans les deux sens, et mesurer ce coût ;
  un tableau de nombres constituerait une autre enveloppe à mesurer, pas un type filaire supplémentaire.
- **Asynchronisme.** `callAsyncJavaScript` accepte des arguments séparés du corps de fonction et attend la Promise
  retournée. `evaluateJavaScript` ne fournit pas cette attente : la sonde renvoie un échec lorsqu'un écho renvoie une
  Promise. Un vrai transport remet les octets au codec JS, qui garde la gestion des appels, erreurs et identifiants de
  l'ADR-003 ; les Promises natives ne remplacent ni ce protocole ni `webFront.ready`. Un reply block conservé doit être
  copié, terminé une seule fois, puis libéré, y compris à la fermeture ; les callbacks tardifs ne gardent pas la session en vie.
- **Cadres et mondes.** Un handler enregistré dans `WKContentWorld.pageWorld` est exposé aux sous-cadres. Le monde
  de contenu n'est pas un contrôle d'origine : vérifier `frameInfo.isMainFrame` et `frameInfo.securityOrigin` pour
  chaque message. La sonde applique ces deux contrôles ; une navigation autorisée reste distincte d'un accès au bridge.
- **Ressources.** `WKURLSchemeHandler` ne peut pas remplacer un schéma que WebKit gère déjà, tel que HTTP(S). Il faut
  un schéma applicatif. Le normaliseur actuel de `ContentPolicy` n'accepte que HTTP(S), et la session WKWebView attend
  une réponse HTTP réussie pour achever son démarrage : ces deux points doivent être adaptés explicitement, sans
  désactiver leurs contrôles pour le chemin HTTP. MIME, modules, origines, stockage, CORS et contexte sécurisé du nouveau
  schéma restent à prouver par la suite partagée ; ce benchmark charge toujours sa page en HTTP.
- **Annulation des ressources.** Après `stopURLSchemeTask`, Apple interdit les callbacks de progression ou de fin sur
  la tâche arrêtée. Le fournisseur doit retirer la tâche de ses opérations vivantes et écarter toute réponse tardive,
  conformément à l'ADR-006. Une ressource directe n'est donc pas un simple alias de `NativeDebugFS` ou d'une réponse HTTP.

Ces API sont disponibles dès macOS 11/iOS 14 pour les messages avec réponse et `callAsyncJavaScript` ; elles ne relèvent
pas le minimum macOS 13.3 du frontend. Elles ne prouvent pas le fonctionnement sur iOS, qui reste à prototyper. Le défaut
macOS reste HTTP tant que le transport complet et les ressources directes ne passent pas les critères d'acceptation.

### Mesures CEF (Linux, 2026-12-24)

`test/web/CEFTransportBenchmark.cpp`, cible manuelle `cef_transport_benchmark`, compare dans une seule fenêtre CEF le bridge
WebSocket et le canal du moteur : une fonction V8 posée dans le processus de rendu, qui répond par une Promise, et un
`CefProcessMessage` dans chaque sens. Le canal porte une chaîne (« chaînes ») ou les octets d'un `ArrayBuffer`
(`CefBinaryValue`, « octets »), ce que les messages de WebKit ne savent pas faire. Même page, mêmes lots et même calcul que
pour WebKitGTK : médiane de cinq exécutions après échauffement, puis médiane de trois lancements. Machine : AMD Ryzen 9 3900X,
Linux 7.0.0-48-generic, GCC 16.1 en Release, CEF 156.0.28 (Chromium 156.0.8078.88), Xvfb. Le lot le plus court a duré de 65 à
74 ms. Les [trois rapports et leur médiane](../benchmarks/linux-cef-2026-12-24.json) sont conservés.

| Sens | Mode | Octets | HTML (µs/appel) | Chaînes (µs/appel) | Octets (µs/appel) | HTML/chaînes | HTML/octets |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| JS → C++ | séquentiel | 16 | 114,5 | 76,1 | 81,0 | 1,5 | 1,4 |
| JS → C++ | concurrent | 16 | 32,0 | 23,1 | 27,0 | 1,4 | 1,2 |
| C++ → JS | séquentiel | 16 | 118,3 | 70,9 | 83,8 | 1,7 | 1,4 |
| JS → C++ | séquentiel | 1024 | 129,7 | 79,1 | 80,1 | 1,6 | 1,6 |
| JS → C++ | concurrent | 1024 | 42,5 | 29,2 | 35,1 | 1,5 | 1,2 |
| C++ → JS | séquentiel | 1024 | 126,0 | 81,1 | 87,8 | 1,6 | 1,4 |
| JS → C++ | séquentiel | 32768 | 422,6 | 235,1 | 176,9 | 1,8 | 2,4 |
| JS → C++ | concurrent | 32768 | 205,1 | 110,4 | 117,1 | 1,9 | 1,8 |
| C++ → JS | séquentiel | 32768 | 385,7 | 261,1 | 147,0 | 1,5 | 2,6 |

Lecture :

- L'écart est du même ordre que sous WebKitGTK : de 38 à 51 µs par aller-retour séquentiel jusqu'à 1 Kio avec des chaînes, et un rapport de 1,4 à 1,9.
- Les octets coûtent un peu plus que les chaînes jusqu'à 1 Kio, et nettement moins à 32 Kio en séquentiel. Un transport CEF porterait donc
  les trames de l'ADR-003 telles quelles, sans l'enveloppe en base64 qu'impose WebKit.
- Le canal répond sur le fil de l'interface, sans le codec ni le passage au contexte du serveur : ces chiffres **majorent** le gain
  d'un transport complet, qui n'existe pas sous CEF et n'a pas été mesuré. Sous WebKitGTK, ces coûts ont annulé l'avantage. Le défaut
  de CEF reste donc le chemin HTML.
- `CEFTransportContracts` vérifie dans CTest les échos, les réponses fausses et les exceptions, sans rien chronométrer.

### Mesures Android : prototype sans serveur local (#1081)

Prototype : `test/tools/android-spike/` (un projet Gradle : une `Activity` Java, `libspike.so` pour JNI et pour le serveur de la
bibliothèque, `run.sh`). Le mode `direct` charge `https://appassets.androidplatform.net/app/spike.html` par
`WebViewClient.shouldInterceptRequest` et échange ses messages par `WebViewCompat.addWebMessageListener` (androidx.webkit 1.18.0) et
`JavaScriptReplyProxy.postMessage` ; chaque message passe par JNI (`GetByteArrayElements`, `NewString`). Le mode `loopback` charge la
même page de `http://127.0.0.1:9002` servie par le serveur de la bibliothèque (`android.permission.INTERNET`,
`usesCleartextTraffic`), les appels passant par `webFront.cppFunction`.

Configuration : le 2026-12-18, émulateur Android 15 (API 35) `x86_64` accéléré par KVM sur un poste Linux, WebView système
`com.google.android.webview` 124.0.6367.219, application Release (optimisée, `debuggable` pour `run-as`), NDK r30, trois exécutions de
chaque mode ; chaque cellule est la moyenne d'une série séquentielle après un appel d'échauffement (`performance.now()` est arrondi hors
isolation inter-origines). Aller-retour JavaScript → C++ → JavaScript, en ms par appel :

| Charge | chaîne | base64 | octets en caractères | `ArrayBuffer` | `fetch` GET | boucle locale, octets | boucle locale, chaîne |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 16 o | 0,31–0,59 | 0,31–0,38 | 0,34–0,70 | 0,38–0,44 | 1,30–1,36 | 0,30–0,59 | 0,28–0,44 |
| 1 Kio | 0,23–0,27 | 0,23–0,27 | 0,20–0,22 | 0,21–0,23 | 0,90–0,97 | 0,42–0,45 | 0,28–0,38 |
| 32 Kio | 0,68–0,78 | 1,32–3,90 | 0,87–3,53 | 0,94–0,98 | 1,00–1,04 | 0,57–0,76 | 0,53–0,67 |
| 256 Kio | 4,99–5,48 | 10,6–12,0 | 6,3–7,1 | 1,24–1,39 | 1,66–1,68 | 3,1–3,7 | 3,5–4,0 |
| 1 Mio | 24,8–25,1 | 48,8–49,9 | 31–34 | 3,7–3,8 | 3,7–4,1 | 9,3–10,5 | 11,2–12,5 |

C++ → JavaScript par `evaluateJavascript` (chaîne reçue et renvoyée) : 0,12 à 0,15 ms à 16 o et 1 Kio, 0,8 ms à 32 Kio, 5,1 à 5,4 ms à
256 Kio, 21 à 23 ms à 1 Mio. Page prête (`webFront.ready` ou événement `load`) : 324 à 362 ms après le début de la navigation en direct,
364 à 382 ms en boucle locale. Après la série : PSS de l'application 84 à 88 Mo, RSS 222 à 226 Mo en direct, 80 Mo et 217 Mo en boucle locale ;
le moteur de la vue tourne dans un processus à part et n'est pas compté. Taille de l'APK (`x86_64` seul) : 6,8 Mo, dont
`libspike.so` 1,77 Mo compressés (19,9 Mo avec les symboles) et `libc++_shared.so` 1,39 Mo. Processus : 52 à 87 ms entre le démarrage du processus et
`onCreate`.

Contrats observés :

- **Aucune écoute.** `/proc/net/tcp` et `tcp6`, lus par le shell, ne contiennent aucun socket à l'état LISTEN du uid de l'application en
  mode direct (un seul en boucle locale). L'application elle-même ne peut pas lire ces fichiers depuis l'API 29 : la preuve se fait
  depuis l'extérieur (`run.sh`).
- **Messages `ArrayBuffer`.** `WEB_MESSAGE_ARRAY_BUFFER` est pris en charge par ce WebView 124 : un `ArrayBuffer` posté par la page
  arrive en `byte[]`, la réponse revient en `ArrayBuffer`. Les autres versions du WebView système n'ont pas été mesurées : la
  disponibilité se teste à l'exécution (`WebViewFeature.isFeatureSupported`) et le repli est l'octet-en-caractère, sans base64.
- **Contexte sécurisé.** `isSecureContext` est vrai pour `https://appassets.androidplatform.net`, `crypto.subtle` et `localStorage`
  existent, les modules ES se chargent avec `text/javascript` ; en boucle locale, `http://127.0.0.1` est aussi un contexte sécurisé.
- **gzip.** Le moteur **ne décode pas** `Content-Encoding: gzip` d'une réponse de `shouldInterceptRequest` : la page reçoit les octets
  compressés. Les ressources sont donc servies décompressées.
- **`Range`.** Une réponse `206` construite dans `shouldInterceptRequest` est refusée par le moteur (`fetch` et `XMLHttpRequest` échouent) ;
  une réponse `200` de la ressource complète est acceptée. Les médias qui demandent des intervalles n'ont pas été essayés.
- **Corps de requête.** `shouldInterceptRequest` ne reçoit pas le corps d'un POST : une ressource du schéma n'est pas une voie binaire
  montante (contrairement à WKWebView, où `HTTPBody` est disponible). La voie montante est le message.
- **Origines.** La liste d'origines de `addWebMessageListener` limite le canal à `https://appassets.androidplatform.net`. Un `fetch` de la
  page vers `http://127.0.0.1:1/` échoue, mais ce n'est **pas** une preuve d'isolation du réseau : aucun serveur n'écoutait ce port,
  le contenu mixte et CORS auraient aussi fait échouer la requête, et le prototype déclare `INTERNET`. La politique de contenu (ADR-008)
  reste donc à appliquer par le frontend ; son test appartient à #1083.

Lecture et limites :

- Le canal direct en `ArrayBuffer` est plus rapide que la boucle locale à partir de 256 Kio (1,3 contre 3,1 à 3,7 ms ; 3,8 contre 9,3 à 10,5 ms
  à 1 Mio), équivalent à 16 o et 1 Kio, et plus lent à 32 Kio (0,94 à 0,98 contre 0,57 à 0,76 ms). **Sans `ArrayBuffer`** les messages sont des chaînes : les charges de 256 Kio et plus sont alors
  plus lentes que la boucle locale (1 Mio : 25 ms en chaîne, 31 à 34 ms en octets-caractères, 49 ms en base64, contre 9 à 10 ms) ; le
  base64 et octets-caractères ne sont pas moins chers que la chaîne native, contrairement à iOS ; la cause n'a pas été cherchée.
- Ces mesures sont celles d'un **émulateur** sur un poste, avec un seul WebView (124) : aucun appareil physique n'était disponible, et
  la mise en arrière-plan du serveur loopback n'a pas été observée. Le critère « au moins un appareil physique » de l'épique reste ouvert.
- Le transport complet (codec, changement de fil, remise au contexte du serveur) n'est pas mesuré ici : #1083 le mesurera.

**Décision (révisable par #1083, #1084 et #1088)** :

1. Le chemin par défaut d'Android est **direct** : `shouldInterceptRequest` et `addWebMessageListener`, aucune écoute, ni
   `android.permission.INTERNET` ni exception de HTTP en clair. Le serveur de la bibliothèque reste sur option explicite pour le
   débogage ; **#1090 (repli loopback) n'est pas justifié par ces mesures** et reste conditionné à une observation sur appareil
   (WebView plus ancien sans `WEB_MESSAGE_LISTENER`, mise en arrière-plan).
2. Le porteur est le message `ArrayBuffer` quand `WEB_MESSAGE_ARRAY_BUFFER` est pris en charge, sans nouveau code de fil ; sinon
   les octets en caractères (comme `DirectBridge`).
3. Le niveau d'API minimal proposé est **28**, celui où la bibliothèque compile (`getentropy`, voir `docs/CROSS_COMPILING.md`), sous
   réserve de la qualification des WebView des appareils de #1088 : `WEB_MESSAGE_LISTENER` dépend du WebView, pas du niveau d'API.
4. Les ressources du schéma sont servies sans compression ni `Range`.

### Mesures iOS : prototype sans serveur local (#1091)

Prototype : `test/tools/ios-spike/` (une application UIKit en C++ par le runtime Objective-C, sans fichier `.mm`, `run.sh`). Le
mode `direct` charge `webfront://app/spike.html` par un `WKURLSchemeHandler` et échange ses messages par
`WKScriptMessageHandlerWithReply` ; le mode `loopback` charge la même page de `http://127.0.0.1:9002` servie par le serveur de la
bibliothèque (`NSAllowsLocalNetworking`), les appels passant par `webFront.cppFunction`. Le processus du mode direct n'écoute sur aucun
socket.

Configuration : le 2026-12-18, Mac Apple silicon, Xcode 27.3, **simulateur** iPhone 11 sous iOS 27.3 (l'agent utilisateur du moteur
annonce « iPhone OS 18_7 »), application compilée en Release avec une cible de déploiement 16.4, trois exécutions de chaque mode,
chaque cellule étant la moyenne d'une série séquentielle après un appel d'échauffement (`performance.now()` est arrondi à 1 ms hors
isolation inter-origines). Aller-retour JavaScript → C++ → JavaScript, en ms par appel :

| Charge | chaîne native | base64 | octets en caractères (`DirectBridge`) | `fetch` POST | `fetch` GET | boucle locale, octets | boucle locale, chaîne |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 16 o | 0,06 | 0,05–0,08 | 0,06–0,09 | 0,22 | 0,15 | 0,22–0,34 | 0,15–0,21 |
| 1 Kio | 0,08 | 0,08–0,09 | 0,08 | 0,18–0,21 | 0,16–0,18 | 0,17–0,18 | 0,15–0,17 |
| 32 Kio | 0,09–0,12 | 0,28–0,32 | 0,22–0,23 | 0,26–0,31 | 0,18–0,23 | 0,46–0,51 | 0,35–0,37 |
| 256 Kio | 0,20 | 1,57–1,73 | 1,10–1,20 | 0,53–0,57 | 0,27–0,30 | 2,13 | 1,47–1,70 |
| 1 Mio | 0,7–0,8 | 6,2 | 4,2–4,3 | 1,6–1,8 | 0,5–0,7 | 7,9–8,6 | 5,3–5,4 |

C++ → JavaScript par `evaluateJavaScript` (chaîne reçue et renvoyée) : 0,11 ms à 16 o et 1 Kio, 0,17 ms à 32 Kio, 0,39 ms à 256 Kio,
1,24 ms à 1 Mio. Page prête : 8 à 13 ms après le début de la navigation en direct, 28 à 52 ms en boucle locale (qui inclut la
poignée de main WebSocket). Empreinte physique après la série : 30,3 à 31,1 Mo en direct, 19,3 Mo en boucle locale ; la différence
n'a pas été expliquée (le moteur de la vue est dans un autre processus dans les deux cas), elle n'est pas une mesure de l'appareil.

Contrats observés dans le mode direct :

- **Contexte sécurisé.** `isSecureContext` est vrai pour `webfront://app`, `crypto.subtle` et `localStorage` existent, les modules
  ES (`import()`) se chargent avec `text/javascript`, `Range` renvoie un 206 avec `Content-Range` ; `origin` vaut `webfront://app`.
- **Corps de requête.** Un `fetch` POST arrive dans `HTTPBody` (mille octets, écho identique) : une ressource du schéma applicatif est
  une voie binaire sans base64 dans les deux sens.
- **gzip.** WebKit **ne décode pas** `Content-Encoding: gzip` d'une réponse d'un schéma applicatif : la page reçoit les octets
  compressés. Le fournisseur de ressources doit donc servir le contenu décompressé (la compression n'a pas de sens sans réseau).
- **WebSocket et origines.** `WebSocket` existe dans la page directe, mais un `fetch` vers `http://127.0.0.1` échoue : le schéma
  applicatif ne parle pas au réseau sans configuration.
- **Scènes.** Avec le SDK d'iOS 26 et suivants, une application sans manifeste de scène (`UIApplicationSceneManifest`) et sans
  délégué de scène est interrompue au démarrage de sa première scène (`EXC_BREAKPOINT` dans UIKit) : la fenêtre appartient à la scène
  (`initWithWindowScene:`), pas à l'application. L'hôte de #1094 la prévoit.

Lecture et limites :

- Sur ce simulateur, le canal direct n'est plus lent que la boucle locale à aucune taille, base64 comprise (1 Mio : 6,2 ms
  contre 7,9 à 8,6 ms). Contrairement à macOS, où le HTML l'emportait dès 32 Kio, le coût de la base64 n'efface donc pas le gain
  ici. Les octets en caractères coûtent environ 30 % de moins que la base64 à 256 Kio et à 1 Mio, sans l'étape de codage ni
  l'excédent de 4/3.
- Ces mesures sont celles d'un **simulateur** : la boucle locale n'y traverse pas un vrai réseau ni la politique d'énergie d'un
  appareil, et le processus de contenu web y tourne sur les cœurs du poste. Aucun iPhone ni iPad physique n'était disponible : le
  critère « au moins un iPhone et un iPad physiques » de l'épique reste ouvert, comme la suspension (sockets d'un processus en
  arrière-plan), qui n'a pas pu être observée.
- Le transport complet (codec, changement de thread, `DirectBridge` en interrogation longue) n'est pas mesuré ici : #1093 le mesurera.

**Décision (révisable par #1093, #1095 et #1098)** :

1. Le chemin par défaut d'iOS est **direct** : schéma applicatif et messages avec réponse, aucune écoute, aucune exception ATS.
   Le serveur de la bibliothèque reste sur option explicite pour le débogage ; **#1100 (repli loopback) n'est pas justifié par ces
   mesures** et reste conditionné à une observation sur appareil.
2. Le premier transport reprend le porteur de `DirectBridge` (octets en caractères, comme WebKitGTK) : plus rapide que la base64,
   sans nouveau code de fil. Une voie `fetch` du schéma applicatif est réservée à un besoin de gros transferts, à mesurer alors.
3. La version minimale proposée est **iOS et iPadOS 16.4** (voir l'ADR-022), sous réserve de la qualification de #1098.
4. Les ressources du schéma sont servies sans compression.

## Autres possibilités des API natives

Hors des canaux de messages mesurés ci-dessus, les API des moteurs offrent des possibilités que le HTML sur boucle
locale n'a pas. Seule la première (WebView2) est mesurée ici ; les autres sont lues dans la documentation des moteurs et
restent à qualifier par un test avant d'être retenues :

| Possibilité | Moteurs | Intérêt pour WebFront | État |
| --- | --- | --- | --- |
| Mémoire partagée sans copie | WebView2 (`CreateSharedBuffer`, `PostSharedBufferToScript`) ; CEF (messages de processus à région de mémoire partagée, à confirmer pour la version épinglée) | Messages binaires sans chaîne intermédiaire : 6 fois le HTML à 32 Kio sous WebView2 | WebView2 mesuré |
| Messages `ArrayBuffer` | Android (`WebMessageCompat` de type `TYPE_ARRAY_BUFFER`, androidx.webkit 1.8.0 et `WEB_MESSAGE_ARRAY_BUFFER`) ; CEF (`CefV8Value::CreateArrayBuffer`) | Porte les octets de l'ADR-003 sans base64 | à qualifier |
| Script injecté au début du document | WebView2 (`AddScriptToExecuteOnDocumentCreated`), WebKitGTK (`WebKitUserScript`), WKWebView (`WKUserScript`) | Fournit l'objet de canal avant tout script de la page, comme l'exige la décision plus bas | à qualifier |
| Réponse par appel | WebKitGTK 2.40+ et WKWebView (message handler avec réponse) | Un appel JavaScript → C++ n'a pas à gérer lui-même ses identifiants ; WebView2 n'en a pas (mesuré avec un identifiant) | WebKitGTK et WKWebView mesurés |
| Réponses de ressources calculées | `WebResourceRequested` (WebView2), `WKURLSchemeHandler`, `CefSchemeHandlerFactory`, `webkit_web_context_register_uri_scheme`, `shouldInterceptRequest` | Sert `fs::Multi` sans socket, avec les mêmes règles de premier fournisseur | à qualifier |
| Hôte virtuel sur dossier | WebView2 (`SetVirtualHostNameToFolderMapping`) | Plus simple, mais contourne `fs::Multi` : réservé au développement | écarté pour la production |
| Objets hôtes synchrones | WebView2 (`AddHostObjectToScript`) | Aucun : contredit l'asynchronisme de l'[ADR-004](ADR-004-appels-asynchrones-et-erreurs.md) | écarté |

Conclusion de cette comparaison : les gains durables viennent des canaux binaires (tampon partagé, `ArrayBuffer`) et des
ressources servies sans socket, pas du simple remplacement du WebSocket par un canal de chaînes.

## Décision

### Le chemin HTML reste normatif

HTTP pour les ressources et WebSocket pour les messages restent le chemin de référence, complet, disponible et testé
pour tous les frontends, y compris ceux qui offrent un accès direct. Sa disponibilité est obligatoire ; son activation
au démarrage dépend du transport choisi. Aujourd'hui, il est le seul chemin implémenté et le défaut de tous les frontends.
Les futurs défauts par plateforme sont proposés plus bas : un défaut direct n'impose pas de démarrer le serveur HTTP.
Le navigateur système, les clients distants et les futures cibles micro-contrôleurs n'utilisent que lui.
Le cœur (`include/webfront/` hors `frontend/`) n'acquiert
aucune dépendance à un transport direct, et le budget de ressources de l'[ADR-016](ADR-016-bootstrap-comme-socle.md)
ne grossit pas pour lui.

### L'accès direct est une capacité facultative de l'adaptateur

Un adaptateur peut offrir deux capacités, indépendantes et facultatives :

1. **Ressources directes** : servir le même système de fichiers composé (`fs::Multi`, [ADR-002](ADR-002-systemes-de-fichiers-composables.md))
   par le schéma ou l'hôte virtuel natif du moteur, sans socket. Les règles de premier fournisseur gagnant, de
   `WebFront.js` non surchargeable et de page de repli s'appliquent à l'identique.
2. **Messages directs** : transporter les messages binaires de l'ADR-003, octet pour octet, par le canal natif du
   moteur. Le transport n'est qu'un porteur d'octets : `Messages.hpp` et le codec de `WebFront.js` restent les seuls
   codecs. Les octets passent en `ArrayBuffer` ou tableau typé quand le moteur le permet, sinon en base64, choix
   mesuré par adaptateur. Aucun format JSON ni objet natif propre au moteur n'est introduit.

### Images partagées de l'hôte (WebKitGTK, #827)

Une troisième capacité facultative ne transporte aucun message : elle met à disposition de la page des octets que
l'application choisit d'écrire en mémoire partagée (`WindowOptions::sharedImages`, `frontend/SharedImages.hpp`). Elle est
retenue pour les grosses images : sur Jetson Orin Nano, à 2,7 Mo par image et tampons matériels des deux côtés, le temps
de bridge passe de 34,5 à 3,4 ms et la cadence de 11 à 17 images par seconde (#827). La part du chemin WebSocket qui coûte
ce temps n'a pas été isolée.

- **Le bridge reste le chemin normatif.** L'annonce d'une image (son numéro) est un appel ordinaire de l'ADR-003, qui ne
  change pas. Une page sans l'objet reçoit les octets par le bridge : c'est à l'application de prévoir ce repli.
- **Mémoire.** Un `memfd` sans nom, scellé : taille fixe, et aucune écriture hors de la projection de l'hôte. Un noyau antérieur à 5.1 ne sait pas l'interdire : la capacité n'y
  est pas offerte.
  Il disparaît avec les processus qui le tiennent. Trois emplacements, chacun marqué du numéro de son image : un lecteur
  rejette une copie dont la marque a changé.
- **Transmission.** Le descripteur est donné par un message de WebKit à une extension du processus web, ce qui ne demande
  aucun objet visible dans `/dev/shm` et reste compatible avec le bac à sable.
- **Origine.** L'extension ne définit `webfrontSharedImages` que dans le document principal dont l'origine effective est
  celle de l'application (une page rendue opaque par une politique `sandbox` n'y a pas accès), et l'adaptateur ne répond qu'à une vue qui l'affiche. Seule la première fenêtre y a accès. Comme
  l'ADR-008, cette restriction n'est pas un bac à sable.
- **Coût.** Une copie reste faite dans le processus web : un `ArrayBuffer` sur la projection le termine (WebKitGTK 2.52).
  L'extension est un module natif à construire (`webfront_add_shared_images()`) et à distribuer avec l'application.
- **Bac à sable.** Le job CI `webkitgtk-sandbox` exécute `WebKitGTKSharedImages-sandboxed` sur Ubuntu 26.04, les espaces
  de noms utilisateur autorisés : le processus web confiné reçoit la mémoire et lit une image. Le test s'ignore là où le
  système refuse le bac à sable, comme sur la machine de développement.

### Une interface de transport sous `WebLink` et dans `WebFront.js`

Côté C++, `WebLink` ne dépend que d'une interface de transport, `weblink::Transport` : envoyer un message, en recevoir
un entier, fermer, signaler une déconnexion, et borner sa file d'écriture comme le font déjà les flux et les journaux. Le
WebSocket du serveur embarqué en est une implémentation (`weblink::WebSocketTransport`). `weblink::ChannelTransport` en
est une autre, pour le canal de messages d'une vue : l'adaptateur lui remet chaque message de la page depuis le thread de
son toolkit et reçoit ceux à envoyer, un à la fois. `BasicWF::attachTransport` relie une page par un tel transport ; elle
est ensuite traitée comme toute autre. L'appelant répond de ce que la mise à niveau WebSocket vérifie sur le chemin HTML :
que le canal appartient au cadre principal d'un document de l'origine de l'application.

Côté JavaScript, `WebFront.js` prend l'objet de canal `__webfrontChannel` que l'adaptateur a défini au début du document,
avant tout script de la page, et le retire de la fenêtre ; sans lui, il ouvre un WebSocket. Le `connect(adresse)` de cet
objet rend ce qui porte les messages, avec la partie de l'interface d'un WebSocket que le pont emploie (`send`, `close`,
`readyState`, `onopen`, `onmessage`, `onclose`, `onerror`). Le handshake et `webFront.ready` gardent leur sémantique.

Les contrats ne changent pas avec le transport : Promise systématique côté JavaScript, appel non typé sans retour et
`std::future`/sender typés côté C++, échec en cas de déconnexion ([ADR-004](ADR-004-appels-asynchrones-et-erreurs.md)) ;
tâches possédées, annulées et jointes ([ADR-006](ADR-006-taches-structurees-et-arret.md)) ; cycle de vie et action
de fin de session de l'ADR-007.

### Ressources directes

Une vue directe (`WebFrontConfig::directView`) charge ses pages depuis une origine fixe, `webfront://app`, par le schéma de
ressources de son moteur. L'adaptateur ne sert rien lui-même : il remet chaque requête au serveur de l'application par une
**connexion interne au processus**, une paire de sockets sans adresse (`http::Server::openInternalConnection`), et rend la
réponse au moteur. Le pipeline est celui d'une connexion acceptée : routes, espaces, fournisseurs de fichiers dans l'ordre de
l'ADR-002, plages, contenu décodé d'une ressource compressée puisque le moteur ne négocie pas (ADR-009), en-têtes de la
politique de contenu. Les mêmes ressources donnent donc les mêmes octets, types et statuts que par HTTP, par construction
et non par une seconde implémentation.

`WebFrontConfig::listen` à faux ne lie alors aucune socket : l'application n'a ni port ni adresse, et son origine est
l'origine directe. Une application peut aussi garder son écoute à côté d'une vue directe.

La politique de contenu ne lit une URL de l'origine directe comme celle de l'application que si sa propre URL en est une
([ADR-008](ADR-008-contenu-de-confiance-et-origines.md)) ; ce qui transmet une URL hors de l'application (fenêtres
surgissantes, navigateur système) reste limité à HTTP(S). Le schéma est enregistré comme contexte sécurisé, au même titre
que la boucle locale, et soumis à CORS comme une origine HTTP.

Limites : la connexion interne demande une paire de sockets (elle n'existe pas sous Windows) ; l'échange est bloquant et
tient donc sur quelques threads de l'adaptateur, jamais sur le thread d'interface ; une réponse est lue entière avant d'être
rendue au moteur, sans flux.

### Premier transport direct : WebKitGTK

Le pont d'une vue directe WebKitGTK passe par un gestionnaire de messages avec réponse
(`webkit_user_content_manager_register_script_message_handler_with_reply`). Trois faits du moteur, vérifiés sur
WebKitGTK 2.52.6, ont fixé sa forme :

- un message ne porte pas d'octets : un `Uint8Array` ou un `ArrayBuffer` posté arrive comme un objet générique, à 9 ms
  pour 1 Kio. Les messages du pont voyagent donc en chaînes, un caractère par octet ;
- le signal ne dit ni le cadre ni l'origine de l'émetteur, et un sous-cadre qui connaît le nom d'un gestionnaire peut
  l'appeler. Mais une page ne peut pas énumérer les gestionnaires de sa fenêtre : le nom du gestionnaire est donc un
  secret du lancement, remis par un script injecté au début du seul document principal de l'origine directe, qui le
  garde dans sa fermeture. C'est le filtrage par cadre et par origine que le moteur permet, et ce n'est pas un bac à
  sable ;
- rien ne pousse un message vers la page sans évaluer du JavaScript : la page garde une requête en attente, à laquelle
  l'application répond par tous les messages en instance.

`frontend/DirectBridge.hpp` porte ce protocole indépendamment du toolkit et multiplexe les connexions d'une page (une par
`WebFrontBridge`) ; chacune est un transport attaché par `BasicWF` (`DirectAccess::openBridge`). Un document qui en
remplace un autre ferme les connexions du précédent. Avec `WebFrontConfig::listen` à faux, la page et son pont n'emploient
aucune socket.

**Mesure du transport complet** (codec de l'ADR-003, passage au contexte du serveur et retour compris), le 2026-12-18 :
mêmes échos par le pont, portés par le canal d'une vue directe ou par le WebSocket (`webkitgtk_direct_view measure-direct`
et `measure-html`, page `test/web/direct-measure.mjs`). Médiane de 5 lots après échauffement du temps moyen par appel, un
seul lancement de chaque, même machine et mêmes réglages que le tableau ci-dessus (Release, Xvfb, `GSK_RENDERER=cairo`).

| Charge | Octets | Mode | WebSocket (µs/appel) | Canal direct (µs/appel) | Direct/WebSocket |
| --- | ---: | --- | ---: | ---: | ---: |
| chaîne | 16 | séquentiel | 128 | 130 | 1,0 |
| chaîne | 16 | 64 en vol | 20 | 114 | 5,7 |
| tableau typé | 1024 | séquentiel | 138 | 148 | 1,1 |
| tableau typé | 1024 | 64 en vol | 27 | 112 | 4,1 |
| tableau typé | 32768 | séquentiel | 583 | 1088 | 1,9 |
| tableau typé | 32768 | 64 en vol | 130 | 775 | 6,0 |
| tableau typé | 1048576 | séquentiel | 9550 | 25900 | 2,7 |

Lecture : le gain que le benchmark initial laissait espérer (un écho sans codec ni changement de thread) ne survit pas
au transport complet. Le canal direct est à égalité pour un petit appel isolé et **plus lent partout ailleurs** : la
conversion des octets en chaîne coûte dès 1 Kio, et la page ne prend qu'un message par connexion à chaque requête en
attente, ce qui divise le débit de 4 à 6 quand plusieurs appels sont en vol. C'est le prix d'une contre-pression exacte :
une écriture n'est acquittée que lorsque la page l'a reçue, de sorte qu'une page qui cesse de demander retient
l'application au lieu de remplir un tampon. Sur ce
moteur, le transport direct ne se justifie que par les contraintes de plateforme et d'exposition, jamais par la
performance. Une voie binaire existe et a été mesurée à part, hors du pont : une requête `POST` au schéma de ressources
porte les octets tels quels (écho brut de 32 Kio en 440 µs contre 950 µs par chaîne, de 1 Mio en 6,5 ms contre 22 ms),
mais coûte plus pour un petit message (163 µs contre 84 µs). L'employer pour les grands messages demande de préserver
l'ordre entre deux voies : ce n'est pas fait.

### Fils d'exécution

Les messages directs arrivent sur le thread du toolkit, en général le thread principal. Le transport les remet au
contexte d'exécution du serveur (`BasicWF::post`) avant tout décodage applicatif ; les callbacks applicatifs ne s'exécutent jamais sur
le thread de l'interface sans décision explicite. Inversement, les envois C++ → JavaScript repassent par le thread
du toolkit lorsque le moteur l'exige (WebKitGTK, WKWebView, WebView2). Les règles de complétion de
[ASYNC_EXECUTION](../ASYNC_EXECUTION.md) restent celles du chemin HTML.

### Origines

Un canal direct n'est accepté que du document principal de l'origine de l'application, avec le filtrage natif du
moteur (règles d'origine d'Android, source de WebView2, cadre principal de WebKit) ; une origine refusée échoue comme
une connexion WebSocket refusée. Comme l'ADR-008, cette restriction n'est pas un bac à sable.

### Mobile

Les futurs frontends Android et iOS seront d'abord directs (ressources et messages) ; le serveur HTTP y reste
disponible sur option, pour le débogage par un navigateur ou l'accès distant. Ils satisfont `FrontendType` et
héritent des scénarios de cycle de vie partagés.

### L'accès direct par défaut des frontends natifs ?

Question posée : puisqu'un frontend natif n'a pas besoin d'un serveur, l'accès direct ne devrait-il pas être son défaut,
ce qui éviterait les autorisations réseau ? Évaluation, d'après les mesures ci-dessus et la documentation :

- **Autorisations évitées.** Un socket d'écoute, même sur la boucle locale, demande `android.permission.INTERNET` à une
  application Android. Les éventuelles exceptions de HTTP en clair et d'ATS dépendent des versions et de la
  configuration décrites plus haut ; leur suppression ne constitue pas à elle seule une justification universelle du
  défaut direct. L'application peut en outre être suspendue en arrière-plan. Sur poste de travail,
  un écouteur lié à `127.0.0.1` ne déclenche en pratique pas l'invite du pare-feu Windows (qui concerne les écouteurs
  ouverts à toutes les interfaces), mais un antivirus, une stratégie d'entreprise ou un autre processus de l'utilisateur
  peuvent encore le voir ; le port par défaut `9002` entre aussi en conflit entre deux applications. Ces points sont à
  vérifier sur chaque plateforme cible et non démontrés par ce benchmark.
- **Performance.** Elle ne tranche pas : le canal de chaînes de WebView2 est plus lent que le HTML, celui de WebKitGTK plus
  rapide. Elle ne justifie un défaut direct que si le transport est conçu autour des canaux binaires.
- **Outils.** L'environnement de développement (terminal, chargement des modules, navigateur système) a besoin du
  serveur HTTP ; le chemin HTML ne peut donc pas disparaître d'un projet de bureau, et un défaut direct ne vaut que pour
  la version distribuée.

Recommandation, sans modifier l'état « Proposée » :

| Cible | Défaut recommandé | Condition |
| --- | --- | --- |
| Android, iOS | direct | Cycle de vie et exposition du port ; règles réseau à qualifier selon les versions prises en charge, sans présumer d'une exception obligatoire partout. |
| WebKitGTK | HTML | Mesuré le 2026-12-18 : le transport direct complet y est plus lent que le WebSocket. Direct sur option seulement, pour une application sans écoute. |
| WebView2, WKWebView, CEF (distribution embarquée) | HTML jusqu'à preuve, puis direct | Critères 1 à 3 ci-dessous remplis, mesures codec et changement de thread comprises, sans régression de la suite Jasmine ; sous WebView2 seulement avec le tampon partagé. |
| Navigateur système, clients distants, micro-contrôleurs | HTML | Seul chemin existant. |

Dans tous les cas, le chemin HTML reste disponible par une option explicite, et le choix du défaut est une décision
d'adaptateur qui ne change ni l'API applicative ni le format.

## Critères d'acceptation

Chacun fera l'objet d'une issue dédiée :

1. L'interface de transport existe dans `WebLink` et `WebFront.js` ; le WebSocket en est une implémentation et toutes
   les suites existantes passent sans modification de leurs attentes.
   **Rempli le 2026-12-18 (#1103)** : `ChannelTransportTests.cpp` porte un handshake, des appels dans les deux sens et une
   déconnexion par un canal sans socket, et la suite Jasmine fait de même depuis une page (« Bridge over a channel »).
2. Un premier transport direct (WebKitGTK ou WKWebView) passe la suite Jasmine partagée par le canal direct, et le
   benchmark mesure ce transport complet (codec et changement de thread compris) face au chemin HTML.
   **Rempli le 2026-12-24 (#1105)** : le transport direct de WebKitGTK est mesuré complet depuis le 2026-12-18, et la suite
   partagée y passe (`WebKitGTKDirectView-jasmine`), avec les mêmes specs, les mêmes attentes et les mêmes fonctions C++. Elle
   s'exécute dans le document principal, seul à recevoir le canal, et non dans le cadre de l'environnement développeur :
   186 specs passent. Les 65 autres n'y ont pas de sens et `test/web/suite/direct/skipped.mjs` les nomme avec leur raison :
   une page dans un cadre n'a pas de pont, une vue reliée par un canal n'ouvre pas de WebSocket et n'appartient à aucun
   espace, WebKitGTK ne garde pas de cookie pour cette origine et n'y lit pas de média. Une exclusion qui ne désigne plus
   rien fait échouer le cas.
3. Les mesures CEF sont ajoutées à cette ADR avec leur configuration (WebKitGTK, WebView2 et WKWebView sont mesurés).
   **CEF mesuré le 2026-12-24 (#1105)** : voir « Mesures CEF ».
   Sous WKWebView, le coût base64 et les règles du schéma applicatif sont vérifiés sur macOS et iOS ; le défaut de chaque adaptateur est arrêté d'après le transport complet.
   **iOS mesuré le 2026-12-18 (#1091), sur simulateur** : voir « Mesures iOS » ; le transport complet reste à mesurer (#1093).
4. Un prototype Android ou iOS charge ses ressources et échange ses messages sans serveur local.
   **Android rempli sur émulateur le 2026-12-18 (#1081)** : `test/tools/android-spike/` ; pas encore sur appareil.
   **iOS rempli sur simulateur le 2026-12-18 (#1091)** : `test/tools/ios-spike/` ; pas encore sur appareil.
   Les deux frontends directs ont remplacé ces prototypes (`AndroidWebViewFrontend`, `UIKitWKWebViewFrontend`), et celui
   d'Android a été vérifié à la main sur une tablette (`docs/ANDROID.md`).

### Ce qui manque pour l'accepter

État au **2026-12-24** (#1134, #1105) : les critères 1, 2 et 4 sont remplis. La décision reste « Proposée » jusqu'à ce que soient faits :

- **critère 3** : la mesure du transport complet sous WKWebView sur iOS ; celle de l'iPhone demande un appareil,
  le simulateur ne disant rien de ses temps (#1132).

## Options écartées et motifs

- **Remplacer le HTML par l'accès direct.** Perd le navigateur système, les clients distants et les micro-contrôleurs,
  et ferait dépendre le cœur de chaque moteur.
- **Garder le serveur local comme seule voie sur mobile.** Peut exiger des exceptions réseau selon les versions, subit la
  suspension en arrière-plan et expose un port aux autres applications de l'appareil.
- **Un format propre au canal direct (JSON, objets natifs).** Crée un second codec par moteur, diverge de l'ADR-003
  et perd les tableaux typés et les bitsets compacts ; les mesures ne montrent aucun besoin qui le justifie.
- **Exposer à l'application les API natives des moteurs.** Rompt la portabilité du code applicatif et le contrat
  `FrontendType` ; l'accès direct reste interne à l'adaptateur.
- **Une seconde implémentation du service des ressources, sans connexion.** Le pipeline HTTP entrelace ses étapes avec
  les lectures et écritures de la socket ; en extraire les règles (routes, plages, décodage, en-têtes) aurait dupliqué un
  chemin chaud très testé et laissé diverger les deux. La connexion interne réutilise ce chemin tel quel.
- **Un canal synchrone (interfaces JavaScript bloquantes).** Contredit l'asynchronisme de l'ADR-004 et bloquerait le
  thread de rendu.

## Conséquences

- **Bénéfice :** des frontends mobiles sans serveur local, un canal non exposé aux autres processus et un débit
  concurrent de 2,0 à 2,3 fois supérieur (mesuré sur WebKitGTK), sans changer le code applicatif ni le protocole.
- **Bénéfice immédiat :** le chemin HTML, qui reste celui de tous, est plus rapide (mesure historique du 2026-10-24, 32 Kio : de 2380 à 705 µs).
- **Coût accepté :** deux transports à tester pour chaque moteur direct ; la suite Jasmine et les scénarios de cycle
  de vie devront s'exécuter sur chacun.
- **Risque :** divergence de comportement entre transports (ordre des messages, déconnexion, taille maximale des
  messages du moteur). Les contrats sont exprimés au niveau de l'interface de transport et prouvés par les mêmes
  suites sur les deux chemins.

## Prescriptions d'implémentation et de génération de code

- Garder le chemin HTML disponible et testé sur chaque plateforme ; permettre de désactiver son serveur au démarrage
  lorsqu'un transport direct est choisi. Ne pas faire dépendre le cœur d'un moteur ou d'un transport direct.
- Ne pas introduire de codec, de type filaire ni de sémantique d'appel propre à un transport ; toute évolution du
  format suit l'ADR-003 sur tous les transports à la fois.
- Remettre les messages directs au contexte d'exécution du serveur ; ne pas exécuter de callback applicatif sur le
  thread du toolkit.
- Filtrer le canal direct par origine et cadre principal ; ne pas présenter ce filtrage comme un bac à sable.
- Mesurer avec `WebKitGTKTransportBenchmark` (ou son équivalent pour le moteur) avant et après tout changement du
  chemin chaud ; un benchmark échoue sur une réponse incorrecte, jamais sur un seuil de temps.
- Ne pas formater de journal coûteux sans tester d'abord son niveau (`log::is`) sur le chemin des messages.

## Sources et vérification

- Règles réseau mobiles : [Android, configuration de localhost](https://developer.android.com/privacy-and-security/security-config#localhost),
  [Apple, NSAllowsLocalNetworking](https://developer.apple.com/documentation/bundleresources/information-property-list/nsapptransportsecurity/nsallowslocalnetworking)
  et [exceptions ATS par adresse IP](https://developer.apple.com/documentation/bundleresources/information-property-list/nsapptransportsecurity/nsexceptiondomains)
  (consultés le 2026-10-25). Les permissions d'écoute, ATS et la politique du trafic en clair sont des règles distinctes.

- Benchmarks manuels : [WebKitGTKTransportBenchmark.cpp](../../test/web/WebKitGTKTransportBenchmark.cpp),
  [WebView2TransportBenchmark.cpp](../../test/web/WebView2TransportBenchmark.cpp),
  [transport-benchmark.html](../../test/web/transport-benchmark.html). Construire explicitement
  `webkitgtk_transport_benchmark` ou `webview2_transport_benchmark`, puis lancer l'exécutable
  depuis `test/web` avec le chemin du rapport JSON en argument. WebKitGTK demande Xvfb sans
  affichage ; WebView2 demande Windows et Evergreen. Ces outils utilisent Release sans
  couverture pour les mesures. Les cas chronométrés CTest et la passe CI `performance-linux`
  ont été retirés par #283 ; [FRONTENDS](../FRONTENDS.md) donne les commandes manuelles.
  Les tests courts `WebKitGTKTransportContracts` et `WebView2TransportContracts` conservent
  les vérifications des réponses natives et des erreurs via `transport-contracts.html`, sans
  lots de mesure ni rapport de performance ; WebView2 conserve aussi les appels par buffer partagé.
  La partie commune est dans [TransportBenchmark.hpp](../../test/web/TransportBenchmark.hpp).
- Régressions du chemin chaud : `Encoding bridge messages writes nothing to the standard output`
  ([MessagesTests](../../test/unit/MessagesTests.cpp)) et `FrameBufferNotFormattedWhenDebugDisabled`
  ([FrameAllocationTest](../../test/unit/FrameAllocationTest.cpp)).
- Benchmark WKWebView : [WKWebViewTransportBenchmark.cpp](../../test/web/WKWebViewTransportBenchmark.cpp),
  [sondes d'API](../../test/web/wkwebview-transport-contracts.html), enregistrement dans
  [WKWebViewSupport.cmake](../../cmake/WKWebViewSupport.cmake). Configuration macOS :
  `-DWEBFRONT_EMBED_WKWEBVIEW=ON -DWEBFRONT_WEBTEST_FRONTEND=WKWebView -DWEBFRONT_ENABLE_TESTING=ON` ;
  `ctest --test-dir <build> -R '^WKWebViewTransport(Benchmark|Contracts)$' --output-on-failure`.
- API publiques Apple (documentation et en-têtes du SDK macOS, vérifiés le 2026-10-25) :
  [corps des messages](https://developer.apple.com/documentation/webkit/wkscriptmessage/body),
  [réponses natives](https://developer.apple.com/documentation/webkit/wkscriptmessagehandlerwithreply/usercontentcontroller(_:didreceive:replyhandler:)),
  [arguments et Promises de callAsyncJavaScript](https://developer.apple.com/documentation/webkit/wkwebview/callasyncjavascript(_:arguments:in:in:completionhandler:)),
  [exposition aux cadres](https://developer.apple.com/documentation/webkit/wkusercontentcontroller/addscriptmessagehandler(_:contentworld:name:)),
  [frameInfo et securityOrigin](https://developer.apple.com/documentation/webkit/wkframeinfo),
  [schémas personnalisés](https://developer.apple.com/documentation/webkit/wkwebviewconfiguration/seturlschemehandler(_:forurlscheme:)),
  [arrêt d'une tâche de ressource](https://developer.apple.com/documentation/webkit/wkurlschemehandler/webview(_:stop:)).
- Autorisations réseau : [règles Android, dont localhost à l'API 37](https://developer.android.com/privacy-and-security/security-config#localhost-configuration),
  [ATS et versions d'iOS/macOS](https://developer.apple.com/documentation/bundleresources/information-property-list/nsapptransportsecurity/nsallowslocalnetworking).
- Voir [FRONTENDS](../FRONTENDS.md), l'ADR-003, l'ADR-004, l'ADR-007 et l'ADR-008.
