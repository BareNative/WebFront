# ADR-029 : Un en-tête léger pour les unités qui n'utilisent que le bridge

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-05 | Proposée | Ambroise Leclerc | `webfront/Bridge.hpp` : frontière à effacement de type entre l'unité qui instancie l'application et les autres (#766). | Branche `766-light-header` |
| 1.1 | 2026-12-06 | Acceptée | Ambroise Leclerc | Acceptation. Mesures de l'unité qui instancie l'application (`HelloWorld.cpp`) : le gain de 30 % n'y est pas atteignable sans remplacer les senders de stdexec ou compiler l'application une fois (ADR-001), `docs/BUILD_TIME_STUDY.md` (#766). | Branche `766-helloworld-breakdown` |
| 1.2 | 2026-12-31 | Acceptée | Ambroise Leclerc | Enregistrement des fonctions d'un espace et `BridgeUI::pendingWrites()` ; les fonctions qui répondent plus tard restent à l'unité de l'application (#1358). | Branche `1358-bridge-space-functions` |

## État et chronologie

**Acceptée** le **2026-12-06** (version 1.1), étendue aux espaces le **2026-12-31** (version 1.2). Décision initiale : **2026-12-05** (version 1.0).

## Contexte

Une unité qui ne fait qu'enregistrer des fonctions C++ ou appeler JavaScript devait inclure `WebFront.hpp` : le serveur,
le réseau, stdexec et les inspecteurs, soit 15,7 s avec GCC 16 en `-O3` (`BUILD_TIME_STUDY.md`). `UI`, `cppFunction` et
`jsFunction` sont des gabarits sur le type de l'application, qu'aucun réagencement d'inclusions ne retire de ces unités.

## Décision

`webfront/Bridge.hpp` donne à ces unités `BridgeUI` et `BridgeFunctions`, sans le type de l'application :

- la frontière est `detail::BridgeTarget` (un navigateur) et `detail::BridgeRegistrar` (un enregistrement), des
  interfaces virtuelles par lesquelles passent des messages binaires entiers ;
- l'encodage et le décodage des valeurs restent des gabarits, instanciés dans l'unité qui connaît les types, avec les
  codecs de `weblink/Messages.hpp` : le format du bridge ne change pas ;
- l'unité qui inclut `WebFront.hpp` instancie l'application et donne les objets légers avec `webfront::bridgeUI(ui)` et
  `webfront::bridgeFunctions(app)`, ou `webfront::bridgeFunctions(space)` pour les fonctions d'un espace (`Space`) : la
  même unité légère, compilée une fois, sert l'application et chacun de ses espaces ;
- `Bridge.hpp` n'inclut ni le serveur, ni le réseau, ni stdexec, ni les watches ; la construction de la seconde unité des
  tests le vérifie pour stdexec.

Une fonction enregistrée ainsi est une fonction de l'application : mêmes noms réservés, mêmes exigences d'appelant,
mêmes comptes et mêmes déclarations TypeScript pour les inspecteurs et `wf bindings`.

## Options écartées et motifs

- En-têtes précompilés et `extern template` : mesurés et écartés (`BUILD_TIME_STUDY.md`).
- Faire de `UI` et `cppFunction` eux-mêmes des types effacés : chaque appel de toute application paierait une indirection
  et les fonctions différées devraient aussi être effacées.
- Une forme de `BridgeFunctions::cppFunction` pour les réponses différées, avec un ordonnanceur effacé (#1358) : elle
  referait, à côté des senders, l'annulation par la page, l'arrêt à la déconnexion et l'attente à la fermeture. L'unité de
  l'application enregistre le sender, qui exécute une fonction ordinaire de l'unité légère (`ASYNC_EXECUTION.md`).
- `import webfront;` : GCC 16.1 se termine par une erreur interne sur stdexec.

## Conséquences

- **Bénéfice :** une unité secondaire ne paie plus le serveur ni stdexec.
- **Coût :** une indirection virtuelle et une copie du message par appel passé par `Bridge.hpp`.
- **Limites :** pas de rappel différé (sender, coroutine, `Stream`), pas de `jsFunctionSender`, pas
  d'outil MCP pour une fonction d'un espace (le MCP est celui de l'application) ; les deux premiers restent dans une unité
  qui inclut `WebFront.hpp`. Un `BridgeUI` ou un `BridgeFunctions` ne doit pas survivre à son application, ni à son espace. Une politique de tampons autre que la politique par défaut s'écrit
  `BasicBridgeUI<Policy>` dans l'unité légère.

## Prescriptions d'implémentation et de génération de code

- Ne rien inclure dans `Bridge.hpp` qui tire le réseau ou stdexec ; mesurer avant d'y ajouter un en-tête.
- Garder `BridgeHost` équivalent à `JsFunction` et à l'enregistrement de `cppFunction` : une règle ajoutée à l'un vaut
  pour l'autre.
- Ne pas présenter `Bridge.hpp` comme réduisant le coût de l'unité qui instancie l'application.

## Sources et vérification

`include/webfront/Bridge.hpp`, `include/webfront/BridgeHost.hpp` ; `test/unit/BridgeLightPage.cpp` et
`BridgeLightTests.cpp`, `test/web/suite/specs/light-bridge-specs.mjs`, `test/cmake/consumer/` ; mesures dans
`docs/BUILD_TIME_STUDY.md`.
