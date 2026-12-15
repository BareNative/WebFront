# ADR-031 : Accueillir une surface de rendu natif sans posséder ni la boucle ni le GPU de l'hôte

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-14 | Proposée | Ambroise Leclerc | Contrat de surface : responsabilités de l'hôte, du moteur et de WebFront, séquences sur ordinateur et dans un conteneur hébergé, table des transitions, threads, emprunts, délais et erreurs (#905, épique #900). | Branche `905-native-surface-adr` |
| 1.1 | 2026-12-14 | Acceptée | Ambroise Leclerc | Contrat livré par #906 à #912 : noms des erreurs, preuve liée à la connexion, suspension propre au conteneur, revue des parcours simulés et surface publique. | Branche `912-graphics-consumer` |

## État et chronologie

**Proposée** le **2026-12-14** (version 1.0), sans code. **Acceptée** le **2026-12-14** (version 1.1) après les essais
du socle (#906 à #910), la revue des deux parcours mobiles simulés (#911) et le consommateur sans SDK (#912). La surface
publique est inventoriée dans [NATIVE_RENDERING](../NATIVE_RENDERING.md#public-surface) ; les adaptateurs de #901 à #904
peuvent encore la faire évoluer, par une nouvelle version de cette décision.

## Contexte

Une application C++ veut présenter sa scène à la cadence de l'écran, jusqu'à 240 Hz sur une configuration qualifiée,
pendant qu'une IHM HTML évolue à son rythme. Aujourd'hui WebFront sert des images par le pont ou une vidéo
(`docs/IMAGE_STREAMS.md`, `docs/VIDEO.md`) : ces chemins conviennent à un client distant, pas à une scène locale qui
devrait rester sur le GPU.

Les éléments en place couvrent une partie du besoin :

- `frontend::FrontendType` (ADR-007) ouvre une fenêtre possédée par WebFront et fait tourner la boucle du toolkit dans
  `show()`. Un système mobile possède au contraire la boucle principale et crée lui-même le conteneur.
- `frontend::UIExecutor` (ADR-020) exécute du travail sur le thread d'interface d'une boucle, attachée par le
  frontend ou par quiconque détient un `UIExecutorHost`.
- `frontend::NativeWindow` (ADR-020) prête un pointeur natif, lisible sur le thread d'interface seulement, sans
  prolonger sa durée de vie.
- `ViewLaunch` et `viewSecretMatches` (ADR-020, règle 3) prouvent qu'une connexion vient de la vue d'un frontend
  intégré.

Rien ne dit ce qu'est une surface, quand elle disparaît, ni qui l'attend. Sur Android, `surfaceDestroyed` peut arriver
pendant une soumission ; une Activity peut être recréée ; sous UIKit, deux scènes sont indépendantes et le GPU ne doit
plus servir une fois en arrière-plan.

## Décision

### 1. Un composant facultatif, sans SDK, sans serveur

Le contrat réside dans `include/webfront/components/graphics/` (ADR-010). Il n'est inclus ni par `WebFront.hpp`, ni par
`Bridge.hpp`, ni par un frontend ordinaire ; il ne dépend d'aucun SDK graphique, de JNI, d'UIKit ou de CEF, et ne
dépend ni du serveur loopback ni d'un transport : il reçoit l'URL et la preuve que la vue doit présenter, quel que soit
le transport qui la sert (ADR-017). Il n'impose ni Vulkan, ni fenêtre de premier niveau, ni singleton graphique, et ne
crée aucun thread.

### 2. Qui possède quoi

| Objet | Propriétaire | Durée de vie | Libération |
| --- | --- | --- | --- |
| Périphérique, files GPU, swapchain, politique de présentation | le moteur (l'application) | libre | par le moteur |
| Boucle d'interface, conteneur | l'hôte (toolkit, système mobile) | libre | par l'hôte, jamais par WebFront |
| **Session graphique** | le code qui l'attache, côté hôte | de `attach` à `detach` | `detach` ou destruction de la poignée |
| Vue web montée | la session | jusqu'au détachement, au remontage ou à la perte du conteneur | destruction de la vue montée, sur le thread d'interface |
| Abonnement aux événements du conteneur | la session | comme la vue | destruction de l'abonnement |
| Preuve de vue | la session | comme la vue | révocation au remontage et au détachement |
| Surface d'une **génération** (et la référence native que l'adaptateur a prise) | l'hôte la crée, la session la prête | de l'annonce au dernier emprunt après la perte | fonction `release` fournie par l'hôte, appelée **une seule fois**, après le dernier emprunt, sur le thread d'interface |
| Emprunt d'une surface | le moteur | jusqu'à la fin des travaux CPU et GPU qui l'utilisent | destruction ou `release()` de l'emprunt, depuis tout thread |
| Connexion WebLink | le serveur (ADR-006) | du handshake à la fermeture | par le serveur |

Une session n'est **pas** une connexion, ni une génération : une vue peut perdre sa connexion et la retrouver sans que la
surface change, et la surface peut disparaître puis revenir sans que la vue se reconnecte.

### 3. Identité

- Une **génération** de surface est un numéro croissant propre à la session, jamais réutilisé. Tout événement et tout
  emprunt désigne sa génération : un événement pour une génération révolue est ignoré, même si l'adresse native a été
  réutilisée.
- Une **vue** a un identifiant unique dans le processus, jamais réutilisé, et son propre secret de lancement, remis par
  l'hôte à la vue qu'il monte, comme `open()` le fait pour un frontend intégré. Une connexion qui le présente est la vue
  `n` ; un `pageId` identique, une adresse de boucle locale ou la connexion d'une vue remplacée ne donnent aucun droit
  sur la surface. Le secret unique de l'application (ADR-020) ne distingue pas deux vues et n'en donne aucun. La preuve
  d'une vue est délivrée par `app.viewProofs()` ; révoquée, la connexion perd aussi la qualité de vue intégrée et de
  client local, y compris pour ses lectures de fichiers déjà ouvertes. L'accès se juge sur ce que détient la
  connexion (`ui.viewGrant()` : vue, preuve, connexion ouverte), rejugé quand un travail différé s'exécute. Une vue montée par un hôte n'a pas de `NativeWindow` : la fenêtre du frontend n'est pas la sienne.

### 4. Capacités, demandées et obtenues

Avant toute allocation, l'attachement confronte la demande de l'application à l'offre du conteneur. Une configuration
réunit trois choix indépendants :

- la **composition** : viewport adjacent à la page, page superposée à la scène, ou texture de l'IHM que le moteur compose ;
- la **présentation** : surface native que le moteur présente lui-même (*cible de présentation*), images du moteur
  importées par le compositeur de l'hôte, ou copie CPU de ces images ;
- le **routage des entrées** : par le toolkit, par la page qui relaie, ou par régions natives.

Les combinaisons impossibles sont refusées (par exemple la texture de l'IHM avec des images importées : deux
compositeurs). L'application choisit elle-même, dans l'ordre, les replis acceptés ; sans repli, une offre insuffisante
est un refus qui dit pourquoi. Aucun passage silencieux à une copie CPU, à une vidéo ou à un navigateur externe : la
copie CPU est une présentation distincte, qu'il faut demander. Un frontend sans support graphique offre « rien », avec
la raison.

### 5. Threads

| Thread | Ce qui s'y exécute |
| --- | --- |
| Interface de l'hôte (`UIExecutor`) | `attach`, `detach`, remontage, événements du conteneur, notifications à l'application, libérations natives |
| Threads du moteur | emprunts, présentation, attente d'un changement ; aucun n'est créé ni imposé par WebFront |
| Serveur | les rappels `cppFunction` des vues (ADR-006) |

Une opération de l'hôte appelée d'un autre thread est **refusée** (`wrongThread`), sauf la demande de détachement
(`requestDetach`), acceptée de tout thread et exécutée sur le thread d'interface. `attach` s'appelle sur le thread
d'interface et rend la main avant le tour de boucle suivant : il ne lance aucune boucle imbriquée.

### 6. Emprunts et révocation

Le moteur ne garde jamais un pointeur natif. Il emprunte la surface de la génération courante, soumet, puis rend
l'emprunt. L'emprunt couvre **tout ce qui utilise la surface**, l'exécution sur le GPU et la présentation comprises :
il est rendu quand la clôture (fence, sémaphore) signale leur fin, pas au retour de la soumission côté CPU. Il se
déplace et se rend depuis n'importe quel thread à cette fin. L'emprunt est refusé si la session est détachée, sans surface, suspendue, non présentable (invisible ou de
taille nulle) ou si la génération est en révocation. Un emprunt en cours reste valable jusqu'à son retour ; le moteur
consulte `current()` avant toute nouvelle soumission.

La révocation (perte, remplacement, détachement) est **asynchrone** : elle refuse aussitôt les nouveaux emprunts, puis
libère la surface quand le dernier emprunt est rendu. L'interface n'attend pas.

Certains systèmes exigent davantage : Android demande que la surface ne serve plus au retour de `surfaceDestroyed`,
UIKit que l'application n'utilise plus le GPU en arrière-plan. L'hôte peut alors, après avoir suspendu ou perdu la surface, appeler une
attente **bornée** (`awaitIdle(délai)`) sur le thread d'interface :

- `idle` : aucun emprunt en cours, les surfaces révoquées sont libérées ;
- `timedOut` : le délai est écoulé ; rien n'est libéré sous un emprunt, et le diagnostic est à la disposition de
  l'hôte ;
- `presenting` : la surface est encore disponible ; il faut d'abord la suspendre ou la perdre.

`timedOut` n'autorise pas le retour d'un rappel qui retire la surface. Sur Android, l'adaptateur **atteint `idle` avant
de rendre la main à `surfaceDestroyed`** : il répète l'attente, et le délai ne sert qu'à journaliser un moteur fautif ;
un moteur qui ne rend jamais ses emprunts bloque le thread d'interface, comme il le bloquerait sans WebFront. Un hôte
qui ne peut pas attendre n'offre pas de présentation native. En plus, l'adaptateur prend, quand il annonce la surface,
**sa propre référence native** (`ANativeWindow_acquire`, rétention de la `CAMetalLayer`, référence sur l'objet du
toolkit), qu'il rend dans `release` : un moteur qui enfreindrait ces règles reçoit une erreur du GPU plutôt qu'un accès
à un objet détruit. Cette référence ne dispense pas d'attendre.

`awaitIdle` ne compte que les emprunts de surface. L'inactivité du GPU qu'UIKit demande en arrière-plan couvre aussi les
autres travaux du moteur, que WebFront ne connaît pas. L'application fournit à l'adaptateur une opération de
**quiescence** qui ne rend la main qu'une fois le moteur arrêté : il a accusé réception de la suspension, n'entamera
aucune soumission avant la reprise, et ses files sont vides. Attendre les files sans cet accusé laisserait une
soumission partir juste après. L'adaptateur l'appelle, après `awaitIdle`, avant de rendre la main au système.

Pour ne pas créer d'attente circulaire, un thread qui détient un emprunt **n'attend jamais le thread d'interface**
(`invokeOnUIThread` en particulier). Le délai borne l'erreur si cette règle est enfreinte. Un emprunt tenu par le thread
qui attend donne `timedOut` : la session ne prétend pas le détecter, un emprunt pouvant changer de thread sans qu'elle
le voie.

### 7. Table des transitions

La session est *attachée* ou *détachée* (état final). Attachée, elle a au plus une génération courante, suspendue ou
non ; les générations révoquées qui ont encore des emprunts se vident indépendamment.

| Avant | Événement (thread d'interface) | Après | Effet |
| --- | --- | --- | --- |
| attachée, sans surface | surface annoncée | génération `g+1` courante | notification |
| génération courante | nouvelle surface annoncée | `g+1` courante | `g` révoquée |
| génération courante | surface perdue (`g`) | sans surface | `g` révoquée, notification avec la cause |
| toute | événement d'une génération révolue | inchangé | ignoré |
| attachée | suspension | suspendue | emprunts refusés |
| suspendue | reprise | non suspendue | emprunts acceptés si présentable |
| attachée | conteneur perdu (recréation attendue) | attachée, sans vue ni surface | vue détruite, preuve révoquée, `g` révoquée |
| attachée | remontage dans un conteneur | nouvelle vue, sans surface, non suspendue | `g` révoquée ; ancienne vue et abonnement détruits avant les nouveaux |
| attachée | conteneur fermé, `detach`, destruction | détachée | tout est révoqué puis libéré |
| détachée | `detach`, événement | détachée | sans effet |

Une recréation dont la capacité retenue n'est plus offerte est un échec signalé (`capabilitiesChanged`) : la surface
n'est pas prêtée, et l'application décide. Une création asynchrone prend un **ticket**
avant de commencer : son résultat, surface ou échec, est écarté si une autre création a été demandée ou annoncée depuis.
La session prend toute surface annoncée, même refusée ou annoncée d'un mauvais thread : `release` est alors exécutée
sur le thread d'interface. Un échec de montage annule ce qui était acquis, sans toucher au conteneur.

### 8. Géométrie et réveil du moteur

La géométrie est donnée en unités logiques (origine en haut à gauche du conteneur), avec l'échelle, les dimensions en
pixels, la rotation, les marges sûres, la visibilité et la fréquence, connue ou non. Les bords sont arrondis séparément
au pixel le plus proche, pour que deux rectangles adjacents ne se chevauchent pas et ne laissent pas d'espace. Chaque
état publié porte une révision croissante : le moteur attend la révision suivante au lieu d'interroger en boucle, et
reçoit l'état le plus récent ; les notifications en attente sont fusionnées.

### 9. Erreurs

Les refus sont des valeurs (`std::expected`), pas des exceptions : capacités (`unsupported`, `incompatible`, sans
support), attachement (`noInterfaceLoop`, `wrongThread`, `invalidContainer`, `capabilities`, `capabilitiesChanged`,
`hostFailure`, `reentrant`, `detached`), événements du conteneur (`SessionError`), emprunt (`detached`, `noSurface`, `suspended`,
`notPresentable`), accès depuis une vue (`notAView`, `foreignView`, `replacedView`, `detached`). Une
exception d'un rappel de l'hôte pendant l'attachement devient un échec d'attachement avec son message.

## Séquence sur ordinateur, boucle de WebFront

`show()` garde son contrat (ADR-007) : la fenêtre, la boucle et le secret de lancement restent ceux du frontend. Le
contrat de surface s'ajoute par une session attachée à un conteneur que le frontend exposera dans cette boucle : aucun
frontend ne le fait encore (#901), la séquence fixe ce qu'il devra respecter.

```mermaid
sequenceDiagram
    participant App as Application
    participant UI as Thread d'interface
    participant S as Session
    participant H as Conteneur (frontend)
    participant M as Moteur
    App->>UI: show() (boucle du frontend)
    UI->>S: attach(conteneur, demande)
    S->>H: offre(), montage de la vue, abonnement
    S-->>UI: rend la main (aucune boucle imbriquée)
    H->>S: surface annoncée (génération 1)
    S->>App: notification
    M->>S: emprunt
    M->>M: soumission
    H->>S: surface perdue (génération 1) pendant la soumission
    S-->>M: current() devient faux, emprunts refusés
    M->>S: retour de l'emprunt
    S->>H: release de la génération 1 (thread d'interface)
    H->>S: surface annoncée (génération 2)
    M->>S: emprunt
    H->>S: conteneur fermé (fermeture de la fenêtre)
    S->>H: destruction de la vue et de l'abonnement
    M->>S: retour de l'emprunt
    S->>H: release de la génération 2
    UI-->>App: show() rend la main
```

## Séquence hébergée, boucle de l'hôte

L'hôte possède la boucle : il détient un `UIExecutorHost`, le réveille comme il veut et appelle `drain()`. WebFront ne
ferme ni la boucle ni le conteneur.

```mermaid
sequenceDiagram
    participant OS as Système (boucle)
    participant H as Conteneur
    participant S as Session
    participant M as Moteur
    OS->>H: création du conteneur
    H->>S: attach(conteneur, demande)
    S-->>OS: rend la main avant le tour suivant
    OS->>H: surface créée
    H->>S: surface annoncée (génération 1)
    M->>S: emprunt
    OS->>H: surface détruite pendant la soumission
    H->>S: surface perdue, awaitIdle(délai)
    M->>S: retour de l'emprunt
    S->>H: release avant le retour du rappel système
    OS->>H: recréation du conteneur (Activity)
    H->>S: conteneur perdu, puis remount(nouveau)
    S->>H: nouvelle vue, nouvelle preuve, abonnement
    H->>S: surface annoncée (génération 2)
    OS->>H: conteneur supprimé
    H->>S: conteneur fermé
```

## Hypothèses à valider

Examinées avec #498 et #904, à éprouver sur l'hôte simulé (#911) puis sur appareils (#904) :

1. Une attente sur le thread d'interface suffit à `surfaceDestroyed` et, avec l'inactivité du moteur, à
   l'arrière-plan UIKit ; un moteur qui tient un emprunt le rend en quelques millisecondes.
2. La session survit à la recréation d'une Activity, pourvu que l'application la détienne hors de l'Activity.
3. Deux scènes UIKit sont deux sessions indépendantes, sans état partagé.
4. L'hôte peut annoncer les marges sûres et la rotation avec la géométrie.
5. La vue et la surface sont deux objets distincts sur les deux systèmes (WebView et SurfaceView, WKWebView et
   CAMetalLayer), ou peuvent être présentées comme telles par l'adaptateur.

## Revue des deux séquences simulées (#911)

`test/unit/GraphicsMobileTests.cpp` rejoue, sur l'hôte de test, une Activity (surface détruite pendant un rendu,
rotation, recréation, reprise) et deux scènes UIKit (marges sûres, suspension puis suppression d'une seule, notification
tardive), avec et sans remplacement de la vue, sans JNI, UIKit, GPU ni serveur.

- **Écart corrigé :** une suspension survivait au remontage, et le nouveau conteneur restait suspendu sans l'avoir
  demandé. La suspension appartient au conteneur : un nouveau montage commence actif, et l'hôte le suspend s'il l'est.
- **Recréation d'Activity :** deux formes, toutes deux représentables. L'adaptateur qui garde la vue hors de l'Activity
  garde le conteneur et ne signale que la surface détruite puis recréée ; la vue et sa preuve sont conservées. S'il la
  détruit, il signale `containerLost` puis l'application appelle `remount`.
- **Retenu :** `surfaceDestroyed` se traduit par `surfaceLost` puis `awaitIdle` répété jusqu'à `idle` ; l'application
  détient la session hors de l'Activity ; les hypothèses 2 à 4 tiennent sur l'hôte simulé.
- **Reste à #904 :** l'hypothèse 1 (durée réelle d'un emprunt, quiescence d'un GPU en arrière-plan) et l'hypothèse 5
  (vue et surface distinctes) ne se vérifient que sur appareils.

## Incidences sur les décisions existantes

- **ADR-006** : aucune nouvelle tâche. La libération native a lieu sur le thread d'interface, et jamais ailleurs.
  L'hôte ferme donc sa boucle après `detach` et après que `awaitIdle` a répondu `idle`. S'il la ferme plus tôt, les
  libérations restantes attendent une opération du thread d'interface sur la session (`awaitIdle`, `detach`) ; celles
  qu'aucune ne demande ne sont pas exécutées, plutôt que d'appeler le toolkit depuis un autre thread.
- **ADR-007** : `show()`, les frontends et leurs options sont inchangés. Un frontend déclarera au besoin ce qu'il
  offre ; sans déclaration, il n'offre rien.
- **ADR-020** : les règles de `NativeWindow` et de la preuve de vue sont conservées. La preuve devient délivrable par
  vue montée en plus du secret de l'application ; le navigateur système n'en reçoit toujours aucune.
- **ADR-017** : le contrat ne dépend ni du serveur loopback ni de l'acceptation d'un transport direct.

## Options écartées et motifs

- Faire passer les pixels de la scène par le pont : contraire à la cadence visée et à l'usage du GPU.
- Laisser WebFront créer le périphérique, la swapchain ou un thread de rendu : imposerait une API graphique et une
  cadence à un moteur qui a les siennes.
- Attendre les emprunts dans la perte de surface : bloque le thread d'interface et invite à l'attente circulaire.
- Un `shared_ptr` sur l'objet natif : prolongerait la vie d'un objet que le système détruit quand il le veut.
- Détacher la session à la perte d'un conteneur : obligerait l'application à reconstruire sa session à chaque
  recréation d'Activity.
- Une preuve commune à toutes les vues : la connexion d'une vue remplacée garderait le droit d'agir.

## Conséquences

- **Bénéfice :** un moteur garde sa boucle, son périphérique et sa politique ; un hôte mobile garde sa boucle.
- **Coût accepté :** l'hôte écrit un adaptateur et fournit la fonction de libération de chaque surface.
- **Risque :** un moteur qui ne rend pas ses emprunts retarde la libération ; l'attente bornée le signale sans forcer.
- **Limites :** aucun frontend ne propose encore de surface (#901) ; le routage des entrées relève de #902 et la texture
  CEF de #903 ; les ports mobiles de #904.

## Sources et vérification

Issues #900 à #912. La proposition est à vérifier par les tests BDD de l'hôte de test (#907), les entrelacements
contrôlés (#908), les géométries (#909), les vues et connexions (#910), les deux parcours mobiles simulés (#911) et le
consommateur sans SDK (#912).
