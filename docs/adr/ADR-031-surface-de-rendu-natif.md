# ADR-031 : Accueillir une surface de rendu natif sans posséder ni la boucle ni le GPU de l'hôte

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2026-12-14 | Proposée | Ambroise Leclerc | Contrat de surface : responsabilités de l'hôte, du moteur et de WebFront, séquences sur ordinateur et dans un conteneur hébergé, table des transitions, threads, emprunts, délais et erreurs (#905, épique #900). | Branche `905-native-surface-adr` |
| 1.1 | 2026-12-14 | Acceptée | Ambroise Leclerc | Contrat livré par #906 à #912 : noms des erreurs, preuve liée à la connexion, suspension propre au conteneur, revue des parcours simulés et surface publique. | Branche `912-graphics-consumer` |
| 1.2 | 2026-12-17 | Proposée | Ambroise Leclerc | Routage des entrées (section 10) : modes et préférence, propriété d'un contact, gestes, causes de libération, régions interactives, repli sûr, limites par type d'entrée (#995, épique #902). | Branche `995-input-routing-adr` |
| 1.3 | 2026-12-17 | Proposée | Ambroise Leclerc | Texture de l'IHM d'une vue sans fenêtre (section 11) : ressource prêtée, copie du moteur, identité et invalidation, synchronisation, images en vol, voie CPU distincte (#1017, épique #903). | Branche `1017-ui-texture-adr` |
| 1.4 | 2026-12-17 | Acceptée | Ambroise Leclerc | Texture de l'IHM (section 11) acceptée après les adaptateurs et les mesures ; 11.6 révisée : `uiTexture` est annoncée sur une plateforme qualifiée et vérifiée à la première image (#1024, épique #903). | Branche `1024-composition-measure` |
| 1.5 | 2026-12-18 | Acceptée | Ambroise Leclerc | 11.6 : `uiTexture` reste provisoire jusqu'à une preuve (image d'essai importée par le moteur, couleurs relues), obtenue en parallèle du chargement de l'interface (#1075, épique #903). | Branche `1075-ui-texture-proof` |
| 1.6 | 2026-12-25 | Proposée | Ambroise Leclerc | 10.8 : l'apparence des régions (boîte, rayon, opacité, étiquette) fait partie de leur publication, en version 2 du format, et l'application entend les régions acceptées (#1226). | Branche `1226-region-attributes` |

## État et chronologie

**Proposée** le **2026-12-14** (version 1.0), sans code. **Acceptée** le **2026-12-14** (version 1.1) après les essais
du socle (#906 à #910), la revue des deux parcours mobiles simulés (#911) et le consommateur sans SDK (#912). La section 11 est à vérifier par les tests d'un producteur simulé (#1018), puis sur CEF
(#1019, #1020). La surface
publique est inventoriée dans [NATIVE_RENDERING](../NATIVE_RENDERING.md#public-surface) ; les adaptateurs de #901 à #904
peuvent encore la faire évoluer, par une nouvelle version de cette décision.

La version 1.2, **proposée** le **2026-12-17**, fixe le routage des entrées (section 10) avant le routeur et les
adaptateurs de #902 ; les versions 1.0 et 1.1 restent acceptées.

La version 1.3, **proposée** le **2026-12-17**, définit la texture de l'IHM (section 11) avant son interface et les
adaptateurs CEF de #903, d'après ce que le prototype de #1016 a observé ([CEF_OFFSCREEN](../CEF_OFFSCREEN.md)).

La version 1.4, **acceptée** le **2026-12-17**, accepte la section 11 après le producteur simulé (#1018), la vue CEF
(#1019 à #1023) et les mesures ([INTERFACE_TEXTURE](../INTERFACE_TEXTURE.md), #1024), avec une révision de 11.6. La
version 1.2 reste proposée.

La version 1.5, **acceptée** le **2026-12-18**, rend `uiTexture` provisoire jusqu'à une preuve de la machine (11.6) ; le
refus n'est plus laissé à la première image de l'interface.

La version 1.6, **proposée** le **2026-12-25**, ajoute aux régions leur apparence (10.8), pour un moteur qui dessine sous
les panneaux de la page. La publication de version 1 et le routage ne changent pas.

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

- la **composition** : viewport adjacent à la page, page superposée à la scène, ou texture de l'IHM que le moteur compose
  (copiée de GPU à GPU, ou téléversée depuis la mémoire CPU : deux compositions, section 11.6) ;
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
un moteur qui ne rend jamais ses emprunts bloque le thread d'interface, comme il le bloquerait sans WebFront.
L'adaptateur ne tient pas la session, qui peut avoir changé de conteneur ou s'être détachée pendant une image : il attend la
surface qu'il a annoncée, par sa génération (`ContainerEvents::awaitRelease(génération, délai)`), sans attendre celle d'un autre conteneur. La même
attente vaut pour une surface seulement suspendue : `idle` dit alors qu'aucun emprunt ne court, et la surface reste annoncée. Un hôte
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

### 10. Routage des entrées (version 1.2)

`InputRouting` nomme qui décide du destinataire d'une entrée. **Destinataire** : la *page* (la vue web, donc le moteur web
et la sémantique HTML) ou la *scène* (le moteur de rendu de l'application).

#### 10.1 Les trois modes et leur ordre de préférence

| Mode | Qui choisit | Ce que reçoit la page | Ce que reçoit la scène | Quand |
| --- | --- | --- | --- | --- |
| `toolkit` | le toolkit, selon la vue ou le widget sous le point | les entrées de sa vue | les entrées de la vue de la scène, hors de la page | viewport adjacent |
| `page` | la page | toutes les entrées de sa vue | ce que la page relaie par ses commandes | superposition, mode simple |
| `regions` | l'hôte, d'après les régions publiées par la page | les contacts commencés sur ses régions | les autres, sans passer par le navigateur | superposition, latence des entrées de la scène |

Une application préfère `toolkit` quand il suffit, puis `page`, puis `regions`, qui reste facultatif. L'ordre reste le
sien (section 4) : WebFront ne choisit pas à sa place. Dans une superposition, la vue web couvre la scène : un
adaptateur n'y annonce pas `toolkit`, qui remettrait tout à la page.

La **transparence visuelle ne choisit pas le destinataire** : un pixel transparent de la page peut lui revenir (zone de
capture), un pixel opaque peut revenir à la scène (réticule). Seules les régions publiées décident ; aucun canal alpha
n'est lu.

#### 10.2 Propriété d'un contact

Un **contact** va du début (doigt posé, pointe posée, premier bouton enfoncé) à la fin (`ended`) ou à l'annulation
(`cancelled`). Les règles :

1. Le destinataire est choisi au **début** et conservé jusqu'à la fin ou l'annulation, quoi que deviennent les régions
   et quel que soit le point où le contact passe. C'est la **capture** : aucune autre règle ne la déplace.
2. Chaque début reçoit **exactement une** fin ou annulation chez son propriétaire.
3. Des boutons supplémentaires d'une souris ou d'un stylet déjà enfoncé rejoignent le même contact, qui finit quand le
   dernier bouton est relâché.
4. Des contacts simultanés commencés dans des zones différentes sont indépendants. **Aucun geste ne se forme entre
   deux propriétaires** : la scène ne voit que ses contacts, la page que les siens. Un pincement à cheval sur une région
   n'est donc un pincement pour personne.
5. Un **survol** (pointeur sans contact) va au destinataire sous le point. Quand il change, l'ancien reçoit une sortie.
6. Une **molette** sans phase va au destinataire sous le point. Un défilement à phases (pavé tactile, inertie) et un
   geste du pavé (pincement, rotation) gardent le destinataire de leur début jusqu'à leur fin.
7. Une entrée synthétisée par le système à partir d'une autre (souris issue du toucher ou du stylet) est écartée par
   l'adaptateur : elle n'est distribuée qu'une fois.
8. Les **gestes du système** (bords, accueil, changement d'application) sont prioritaires : l'adaptateur ne les retient
   pas ; quand le système reprend un contact, il est annulé. Les marges sûres de la géométrie ne changent pas le
   destinataire.

| Avant | Événement | Après | Effet |
| --- | --- | --- | --- |
| aucun | début sur une région de la page, ou repli sûr (10.5) | à la page | l'adaptateur le remet à la vue web |
| aucun | début hors des régions de la page | à la scène | mis en file pour le moteur |
| aucun | début pour la scène sans surface, hors de la surface, ou file pleine | aucun | écarté en entier, fin comprise |
| possédé | déplacement | inchangé | remis au propriétaire |
| possédé | fin ou annulation | aucun | remise au propriétaire |
| possédé | cause de libération (10.3) | aucun | **une** annulation au propriétaire ; la suite du contact est ignorée |
| possédé | nouveau début avec le même identifiant | nouveau contact | l'ancien est d'abord annulé |
| aucun | déplacement, fin ou annulation d'un contact inconnu | aucun | ignoré |
| tout | événement d'une génération révolue | inchangé | ignoré |

#### 10.3 Causes de libération

Une libération annule les contacts, le survol, les défilements et les gestes en cours du côté indiqué, et libère les
captures.

| Cause | Scène | Page | Régions |
| --- | --- | --- | --- |
| perte de focus de la fenêtre | annulés | annulés | conservées |
| suspension | annulés | annulés | conservées |
| perte ou remplacement de la surface | annulés | conservés (la vue reste) | périmées |
| remplacement de la vue, conteneur perdu | conservés | annulés | abandonnées |
| déconnexion de la page | conservés | annulés | abandonnées |
| détachement, fermeture | annulés | annulés | abandonnées |

#### 10.4 Régions

Une **publication** est la description complète, qui remplace la précédente, de ce qui revient à la page :

| Champ | Sens |
| --- | --- |
| version | version du format (1, ou 2 avec l'apparence de 10.8) |
| vue | prouvée par la connexion (`ui.viewGrant()`), jamais déclarée par la page |
| génération, époque | la surface et la géométrie pour lesquelles la page a mesuré ; l'**époque** est un numéro de l'hôte, qui croît à chaque nouvelle génération et à chaque changement de taille, d'échelle, de rotation ou de marges |
| document, séquence | identifiant tiré par chaque document chargé, et numéro croissant dans ce document |
| fenêtre de vue | largeur et hauteur de la fenêtre visuelle de la page, en pixels CSS |
| modale | toute la vue revient à la page |
| régions | rectangles (repère : coin haut gauche de la fenêtre visuelle ; unité : pixel CSS), du bas vers le haut, chacun `page` ou `scene` |

L'hôte rapporte un point à la fenêtre de vue en proportion de la vue (`x · largeur_CSS / largeur_logique`), si bien que
ni le zoom de la page ni l'échelle de l'écran n'entrent dans la publication. Le destinataire d'un point est celui de la
**région la plus haute** qui le contient ; hors de toute région d'une publication valide, c'est la scène.

Bornes : au plus 256 régions, valeurs finies, tailles positives ou nulles, coordonnées de magnitude au plus 10⁷, fenêtre
de vue strictement positive. Une publication hors bornes ou d'une autre version est refusée **et abandonne les précédentes** (repli sûr).
Une publication d'une autre vue, d'une époque ou d'une génération révolue, d'une séquence passée (y compris après un refus) ou d'un document remplacé
par un autre, est ignorée sans rien changer. L'hôte demande à la page de republier quand l'époque change.

#### 10.5 Repli sûr

Sans publication valide (avant la première, après un rechargement, une reconnexion, un changement d'époque ou de vue,
ou un dépassement des bornes), **la page reçoit tout** : le HTML reste utilisable et la scène reste commandable par le
relais du mode `page`. La page écrit donc le même relais pour les deux modes : en `regions`, elle ne voit que ce que
l'hôte lui laisse. Le diagnostic dit pourquoi les régions sont absentes. Il n'y a pas d'expiration par le temps : une
page dont le script est bloqué garde ses régions, et la scène continue de recevoir ses entrées.

#### 10.6 Limites d'un adaptateur

`Configuration` ne décrit que le mode. Un conteneur dit, pour un mode donné et par type de pointeur (souris, toucher,
stylet), ce qu'il fait de l'entrée : `routed` (vérifié avec de vrais événements ou des événements injectés, ce que le
guide de l'adaptateur précise), `pageOnly` (remise à la page seulement), `unsupported`, ou `unverified` (défaut). Ces
limites ne participent pas à la négociation : elles informent l'application et la
[matrice de qualification](../INPUT_DEVICE_QUALIFICATION.md), qui distingue l'observé sur appareil, le simulé, le refusé et le non testé.

#### 10.7 Threads et simulation

Le routage, les publications acceptées et les libérations s'exécutent sur le thread d'interface. La scène lit ses
entrées d'une **file bornée**, depuis son thread, sans bloquer l'interface : les déplacements se regroupent, les débuts,
fins et annulations ne se perdent jamais (un début n'est accepté que si sa fin a sa place). La page ne fait aucun
aller-retour synchrone par événement. Le contrat ne suppose ni messages Win32, ni CEF, ni souris : un événement neutre
porte identifiant, type de pointeur, phase, position logique, boutons, touches de modification tenues (Maj, Contrôle,
Alt, Méta), pression si connue et horodatage, et chaque règle
ci-dessus se vérifie par des événements simulés. Il vaut pour une texture de l'IHM (#903), où le moteur remet lui-même
les entrées à la page, et pour les hôtes mobiles (#904).

#### 10.8 Apparence des régions (version 1.6)

En superposition, la page ne voit pas la scène : `backdrop-filter` n'y peut rien, et un panneau translucide qui floute la
scène est dessiné par le moteur. Il lui faut, pour chaque panneau et à chaque image d'une transition, sa boîte, le rayon de
ses coins et son opacité.

**Ces attributs appartiennent à la publication des régions**, pas à un canal voisin. Les deux descriptions mesurent les
mêmes éléments au même instant, dans le même repère et pour la même géométrie ; un second canal referait le document, la
séquence, l'époque et le refus d'une autre vue, et pourrait décrire une autre image que les régions.

- Un élément les donne s'il porte `data-webfront-region-tag` : boîte entière (la région n'en garde que la partie visible),
  rayon tel qu'il est dessiné, opacité avec celle de ses ancêtres, et la valeur de l'attribut, que l'application interprète.
- Une page qui n'étiquette rien publie la version 1, **à l'octet près** comme avant. La version 2 passe par une autre fonction
  du pont. Une apparence en version 1 est hors bornes ; l'étiquette tient en 256 octets.
- Un élément étiqueté qui ne prend pas le pointeur est publié avec le genre `visual` : dessiné, ignoré du routage. Un
  panneau qui se ferme laisse ainsi la scène recevoir les contacts avant d'avoir disparu.
- `RegionChannel::onRegions` donne sur le thread d'interface chaque publication acceptée, avec la géométrie pour laquelle elle
  a été mesurée, puis **une fois** leur abandon (page fermée ou remplacée, publication refusée, surface perdue). Les refus
  sont ceux de 10.4. Un changement de géométrie seul n'abandonne rien : la page republie aussitôt, et le fond d'un panneau
  ne clignote pas pendant un redimensionnement.
- Suivre une transition se demande (`follow: 'animations'`), au plus une publication par image. Par défaut, la page publie au
  début et à la fin, ce qui suffit aux entrées.

La publication arrive au moteur **après** que la page a mesuré : le fond dessiné suit le panneau avec au moins une
image de retard. Rien n'est synchronisé entre les deux compositions.

### 11. Texture de l'IHM (version 1.3)

Avec la composition `uiTexture`, une vue **sans fenêtre** peint l'IHM, et le moteur la compose dans sa propre image
finale. Trois objets ont trois durées de vie distinctes :

| Objet | Propriétaire | Durée de vie |
| --- | --- | --- |
| **Ressource prêtée** par le navigateur (tampon partagé ou pixels) | le navigateur | le rappel de peinture, et lui seul ; aucun descripteur, pointeur ni handle n'en sort |
| **Texture de l'IHM** (la copie) | le moteur, qui la crée et la détruit à la demande de l'échange | de sa première copie à la fin de sa génération et de son dernier emprunt |
| **Cible de présentation** | l'hôte, empruntée par le moteur (section 6) | la génération de surface |

La texture ne dépend pas de la cible : un redimensionnement de la surface, une perte ou une suspension ne détruisent pas
les textures de l'IHM ; la session ne sait rien d'elles. L'adaptateur qui relie les deux invalide les textures quand la
vue est remplacée ou détachée, et publie la taille de la vue d'après la géométrie.

#### 11.1 L'échange

Un **échange** (`UiTextureExchange`) relie un **producteur** (l'adaptateur de la vue, sur le thread d'interface) et un
**consommateur** (le moteur, sur ses threads). Le moteur lui fournit une **fabrique** de textures ; une texture sait se
remplir d'une **source** et se détruire. La source décrit une image complète sans aucun type d'un navigateur ni d'un SDK
graphique : un tampon DMA-BUF (format, modificateur, plans), des pixels en mémoire, ou un handle de partage de la
plateforme (D3D11, IOSurface). La fabrique refuse, avec une raison, ce qu'elle ne sait pas lire : format, modificateur,
périphérique.

La copie a lieu **pendant le rappel du navigateur**, sur son thread, et ne rend la main qu'une fois :

1. l'écriture de la source terminée (clôture implicite ou explicite de la source attendue) ;
2. la lecture de la source terminée par le GPU ;
3. la texture écrite complète et lisible par les files du moteur.

Aucune autre preuve n'existe : le navigateur reprend la ressource au retour. Une copie asynchrone qui rendrait la main
avant est interdite.

#### 11.2 Identité et invalidation

Une image publiée est identifiée par **(vue, génération, numéro)** : la vue prouvée (section 3), un numéro de
génération de l'échange, croissant et jamais réutilisé, et un numéro d'image croissant dans la génération.

| Cause | Effet | Emprunts en cours |
| --- | --- | --- |
| remplacement de la vue | nouvelle génération ; rien à composer jusqu'à la première image de la nouvelle vue | `stale` : le moteur les rend sans les composer de nouveau |
| redimensionnement ou changement d'échelle | nouvelle génération ; une image de l'ancienne taille n'est plus proposée | `resized` : le moteur peut garder le sien jusqu'à la première image à la nouvelle taille, **sans l'étirer**, coin haut gauche, rogné |
| perte du périphérique du moteur | nouvelle génération ; les anciennes textures ne sont plus proposées, une nouvelle fabrique est donnée | `stale` |
| fin de la vue, détachement | plus rien n'est proposé ; publications refusées | `stale` |
| arrêt | état final | `stale` ; l'arrêt attend, avec délai, la copie et les emprunts en cours |

Une publication d'une vue ou d'une taille révolue est **refusée** (rappel tardif) sans copie.

#### 11.3 Table des transitions d'une texture

| État | Événement | État suivant | Effet |
| --- | --- | --- | --- |
| libre | début de copie (producteur) | en écriture | |
| en écriture | copie réussie, génération courante | **dernière** | l'ancienne dernière devient libre, ou retenue si elle est empruntée ; jamais composée, elle compte comme abandonnée |
| en écriture | copie échouée | libre | l'échec est compté et signalé ; la dernière reste |
| en écriture | la génération a changé pendant la copie | détruite | l'image est abandonnée |
| dernière | emprunt | dernière, empruntée | |
| empruntée ou retenue | dernier emprunt rendu, génération courante | libre (ou dernière) | |
| libre ou dernière | fin de sa génération | détruite | détruite une seule fois |
| empruntée ou retenue | fin de sa génération | mourante | détruite au retour du dernier emprunt |

#### 11.4 Threads, images en vol et mémoire

| Thread | Ce qui s'y exécute |
| --- | --- |
| Interface de l'hôte | vue, taille, popup, publication (donc la copie) |
| Threads du moteur | emprunt, composition, retour des emprunts, remplacement de la fabrique |

- Aucun thread n'attend l'autre pour avancer : le producteur n'attend jamais le moteur, `acquire()` n'attend jamais le
  navigateur et rend la **dernière image complète**, autant de fois que demandé. Une IHM immobile ne coûte donc aucune
  copie.
- Un emprunt couvre la composition **jusqu'à la fin des travaux du GPU** qui lisent la texture, comme pour la surface.
  Le moteur détient au plus `F` emprunts à la fois (ses images en vol, 2 par défaut) ; un de plus est refusé.
- Il faut au plus `F + 2` textures par couche : `F` empruntées, la dernière, et celle en écriture. Le producteur trouve
  donc toujours une texture, sans toucher à une empruntée. Deux couches (page et popup) ; les générations mourantes
  ajoutent au plus `F` textures empruntées.
- Quand le moteur est en retard, la nouvelle image **remplace** la dernière non empruntée, qui est comptée comme
  abandonnée. Il n'y a pas de file.
- La fabrique et les textures sont appelées hors de tout verrou. Une texture est détruite sur le thread qui termine sa
  dernière utilisation : sa destruction est sûre depuis tout thread.

#### 11.5 Image, couleurs, échelle et popups

- L'image est BGRA ou RGBA 8 bits, **alpha prémultiplié**, valeurs encodées sRGB, origine en haut à gauche ; ses
  dimensions sont celles de la vue en pixels (unités logiques multipliées par l'échelle).
- Le moteur compose dans l'espace encodé, comme le navigateur : `cible = source + (1 - alpha) × cible`, sur des vues
  sans conversion sRGB. Un moteur qui calcule en linéaire encode sa scène avant cette passe.
- Un **popup** (liste déroulante) est une seconde couche, avec sa propre image et son rectangle en pixels de la vue,
  composée au-dessus de la page tant que le navigateur la montre ; fermé, ses textures sont libérées comme à une fin de
  génération.

#### 11.6 La voie CPU est un choix distinct

L'offre nomme deux compositions : `uiTexture`, où l'image du navigateur est copiée de GPU à GPU, et `uiTextureUpload`,
où le navigateur peint en mémoire CPU et le moteur la téléverse. Elles se demandent et se négocient comme toute
configuration (section 4) : la seconde n'est prise que si l'application l'a listée. Les deux exigent `nativeTarget`.

Un conteneur n'annonce `uiTexture` que sur une **plateforme qualifiée** (version 1.4). Il ne connaît ni le GPU du moteur
ni ce que le navigateur prêtera avant la première peinture : celle-ci vérifie la machine. Si le navigateur peint en
mémoire CPU, ou si le moteur refuse l'image (autre GPU, disposition illisible), la vue ne propose rien et dit pourquoi ;
rien n'est téléversé en silence, et l'application qui a listé la voie CPU la demande par une nouvelle session.

**Une offre provisoire, une preuve (version 1.5).** Sur une machine que personne n'a qualifiée (pilotes NVIDIA ou Intel, deux
GPU), l'offre `uiTexture` reste **provisoire** : elle n'est confirmée à l'application que par un essai réussi sur la
machine. L'adaptateur ouvre, en même temps que la vue de l'interface, une petite vue d'essai de 64 x 64 pixels dont la
page est faite de quatre couleurs. Sa première image partagée est importée par le moteur dans une texture à part, relue en
mémoire et comparée couleur par couleur (`graphics::proveSharedImage`, tolérance de 2 par canal) ; un moteur qui ne sait
pas relire ses textures (`UiTexture::read`) n'obtient pas la preuve. L'interface se charge sans attendre : l'essai
ne se place pas sur son chemin ; son coût n'a pas été mesuré avec cette implémentation (le prototype de #1075 : sans écart mesurable avec un profil déjà créé). `UiTextureExchange::proofState()` dit
l'état (`unproven`, `pending`, `confirmed`, `refused` avec sa cause). Au refus, ou si l'image d'essai n'arrive pas en 5 s,
la vue de l'interface se termine avec cette cause, et WebFront passe au repli que l'application a listé, et à aucun
autre. Un nouveau périphérique du moteur (`replaceFactory`) efface la preuve. L'ADR 1.4 s'en remettait à la première image
de l'interface : elle dépend de la page, pas de la machine, et la couleur n'y était pas vérifiée.

#### 11.7 Entrées

La vue sans fenêtre ne reçoit rien par elle-même. L'hôte reçoit les entrées de sa fenêtre, le routeur de la section 10
décide, et l'adaptateur remet à la page celles qui lui reviennent, sur le thread d'interface ; la scène lit les siennes
de la file. Un adaptateur y annonce `page` et `regions`, pas `toolkit` : aucune vue n'est sous le pointeur.

#### 11.8 Options écartées

- **Importer la ressource prêtée et la garder** : le navigateur la réutilise au retour du rappel.
- **Une texture unique réécrite en place** : impose d'attendre le moteur ou déchire l'image qu'il lit.
- **Une file d'images** : ajoute de la latence sans rien montrer de plus, et sa borne impose d'attendre ou d'abandonner.
- **Des copies partielles d'après les rectangles modifiés** : chaque texture aurait son propre retard à rattraper ; la
  copie entière coûte une fraction de milliseconde ([CEF_OFFSCREEN](../CEF_OFFSCREEN.md)). À revoir si la mesure (#1024)
  le justifie.
- **Un champ de plus dans `Configuration` pour la source** : il n'aurait de sens que pour une composition.
- **Un repli automatique sur la voie CPU** : cache une perte de performance et de garanties.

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
- **Limites :** aucun frontend ne propose encore de surface (#901) ; le routage des entrées relève de #902 (section 10)
  et la texture de l'IHM de la section 11 (#903). Android a un premier adaptateur (`frontend/AndroidSurface.hpp`, #904), exécuté sur émulateur
  seulement ; iOS n'en a pas.

## Sources et vérification

Issues #900 à #912, puis #902 et #995 pour le routage des entrées. La proposition est à vérifier par les tests BDD de l'hôte de test (#907), les entrelacements
contrôlés (#908), les géométries (#909), les vues et connexions (#910), les deux parcours mobiles simulés (#911) et le
consommateur sans SDK (#912).
