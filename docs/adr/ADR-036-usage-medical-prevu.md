# ADR-036 : Prévoir l'usage de WebFront dans un dispositif médical et en tenir le dossier logiciel

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2027-01-02 | Proposée | Ambroise Leclerc | Proposition initiale (#1395) : usage prévu, ce que WebFront affirme et n'affirme pas, profondeur des preuves, première plateforme, règles des enregistrements et des citations. | Branche `1395-adr-medical` |

## État et chronologie

**Proposée** le **2027-01-02** (épique #1395, story 1), avant tout document du dossier. Le mainteneur a retenu la profondeur
des preuves (section 3) et la première plateforme (section 4) ; les [questions ouvertes](#questions-ouvertes) restent à
trancher. Elle sera acceptée quand les [critères](#critères-dacceptation) seront remplis.

Tant qu'elle est proposée, **aucun usage médical de WebFront n'est déclaré** : le profil, le registre et les documents
qu'elle décrit n'existent pas encore.

## Contexte

Un fabricant qui intègre une bibliothèque dans le logiciel d'un dispositif médical doit dire, selon l'IEC 62304, s'il la
traite comme un SOUP (logiciel de provenance inconnue). Résumée avec nos mots, la définition vise deux cas :

1. un logiciel déjà développé et généralement disponible, qui n'a pas été développé **pour être incorporé** à un dispositif
   médical ;
2. un logiciel développé auparavant, dont le processus de développement n'a pas laissé d'**enregistrements adéquats**.

WebFront relève aujourd'hui des deux. Aucun texte ne prévoit cet usage, et le [registre des ADR](README.md) écartait les
exigences médicales. Le projet a des ADR datées, des tests, des relectures et des dépendances fixées, mais ni exigence
identifiée, ni traçabilité, ni analyse de risque, ni liste d'anomalies connues par version.

Écrire des documents ne répond qu'au second cas. Le premier demande une décision : que cet usage soit prévu, délimité et
suivi dans la durée. C'est l'objet de cette ADR.

Le modèle de dossier est celui de
[MduX](https://github.com/Compliatory/MduX/tree/develop/software_development_file) : des modèles vierges, les mêmes documents
remplis pour la bibliothèque, et un registre lisible par une machine. Ses exigences de produit et ses choix techniques ne
sont pas repris.

## Décision

### 1. Usage prévu

WebFront prévoit d'être incorporé au logiciel d'un dispositif médical **comme bibliothèque d'interface**, dans les limites
d'un **profil médical** : une liste fermée d'éléments, une plateforme et une configuration, versionnées avec le code.

- Hors du profil, aucun usage médical n'est prévu. L'environnement développeur, l'automatisation, le MCP, l'exécution de
  scripts d'agent, la mise à jour et CEF en sont exclus. La story 2 fixe la liste et la fait contrôler par CMake.
- Le profil ne change rien pour les autres applications : ni dépendance, ni option par défaut, ni ressource du cœur
  (ADR-001, ADR-016).
- L'usage prévu est **suivi** : une modification d'un élément du profil met à jour ses enregistrements dans la même PR.
- Retirer un élément, une plateforme ou l'usage prévu lui-même est une nouvelle version de cette ADR, annoncée dans le
  changelog. Une version déjà publiée garde son dossier.

Aucune maîtrise de risque d'un dispositif ne doit reposer sur le seul affichage de la page : le moteur web peut se figer,
s'arrêter ou montrer une valeur périmée sans que WebFront le sache.

### 2. Ce que WebFront affirme, et ce qu'il n'affirme pas

| WebFront affirme, preuves à l'appui | WebFront n'affirme jamais |
| --- | --- |
| l'usage prévu et son périmètre | être conforme, certifié ou validé |
| les exigences des éléments du profil et les tests qui les vérifient, pour un commit donné | une classe de sécurité, pour lui-même ou pour un dispositif |
| les modes de défaillance connus de la bibliothèque et leurs maîtrises | une gravité, une probabilité ou une acceptabilité : elles dépendent du dispositif |
| les anomalies connues, les dépendances et leurs versions | ne pas être un SOUP |

- **Le fabricant conclut**, dans son système qualité. Le dossier lui donne les preuves pour chacun des deux cas de la
  définition, et leurs limites.
- **S'il traite WebFront comme un SOUP**, le même dossier lui sert à l'évaluer : exigences, environnement requis, anomalies
  connues, vérifications.
- **Le moteur web reste un SOUP**, comme le système d'exploitation et les autres dépendances que WebFront n'a pas
  développées. Aucun document du projet n'y change rien.

### 3. Profondeur des preuves : classe B, registre prêt pour la classe C

Une bibliothèque n'a pas de classe de sécurité : le fabricant l'attribue à son logiciel et à ses éléments. « Viser B » veut
dire ici que le dossier cherche à fournir ce qu'un fabricant demande à un élément de classe B : plans, exigences,
architecture, vérification des unités, intégration, traçabilité, gestion des problèmes et des versions.

La classe C demande en plus, pour l'essentiel, une conception détaillée de chaque unité et de ses interfaces, et des critères
d'acceptation supplémentaires pour les vérifier. Le registre prévoit ces champs dès l'origine, facultatifs :

- un champ vide signifie « non fourni », jamais « sans objet » ;
- remplir ces champs pour un élément ne change ni ses identifiants ni ses autres enregistrements ;
- **aucun identifiant ne contient de classe**, ni de numéro de clause : ils survivent à un changement d'édition.

Le contenu exact attendu par classe est à vérifier dans un exemplaire de la norme avant que le registre soit figé (story 4).

### 4. Première plateforme : Linux, WebKitGTK, sans port ouvert

Le premier profil est celui d'une application de bureau ou d'un panneau dont l'interface est dans le même processus que le
serveur :

| Élément | Choix |
| --- | --- |
| Système et moteur | Linux, `WebKitGTKFrontend` |
| Ressources et pont | vue directe (`directView = true`), sans socket d'écoute (`listen = false`) |
| Construction | mode distribution (`WEBFRONT_DISTRIBUTION`), bac à sable de WebKit exigé |
| Interface | embarquée dans l'exécutable, sans racine de documents |

Sans port, le pont n'est joignable ni d'une autre machine, ni par une connexion d'un autre programme : ces dangers sortent du
périmètre au lieu d'y être maîtrisés. Cela ne protège pas d'un programme qui a déjà les droits de l'utilisateur sur le
processus : cette protection revient au système et au fabricant. Ce choix a un coût, mesuré ou constaté dans
[le guide](../FRONTENDS.md#direct-view) :

- le pont par le canal de la vue est plus lent que le WebSocket, sauf pour un petit appel isolé ;
- ni cadre relié au pont, ni espaces, ni cookies, ni lecture directe de `<audio>` et `<video>` ; une réponse est lue
  entière avant d'être affichée ;
- les specs Jasmine partagées y passent, sauf celles qui supposent une socket, un cadre ou un cookie, exclues nommément.

Cette voie relève de l'[ADR-017](ADR-017-acces-direct-aux-frontends.md), **encore proposée** : il lui manque une mesure sur
iPhone, sans rapport avec Linux. Le profil ne sera déclaré qu'une fois acceptée la partie de l'ADR-017 dont il dépend.

Les versions de la distribution, de WebKitGTK et du compilateur sont fixées par la story 2, selon les niveaux de
l'[ADR-022](ADR-022-profils-et-niveaux-de-support.md). Une autre plateforme (WebView2, WKWebView, appareil sans écran) est un
autre profil, avec ses propres preuves : une preuve obtenue sur l'une ne vaut pas pour l'autre.

### 5. Le dossier et son registre

Le dossier est `software_development_file/`, à la racine, comme dans MduX. Sa création ajoute une entrée à la liste fermée
de `RepositoryLayout`. Il sépare les modèles vierges pour le fabricant, les documents remplis pour WebFront et le registre.

- **Un registre, pas des copies.** Un document résume et renvoie aux enregistrements ; il n'en recopie pas les lignes.
- **Dire vrai sur le passé.** Un enregistrement écrit après le code porte `retrospective` et sa date réelle ; aucun n'est
  antidaté. Une nouvelle fonction du profil est enregistrée avant son code, `prospective`. Une exigence rétrospective ne
  prouve pas que le code a été développé selon elle, et le dossier le dit : au fabricant de juger si cela lui suffit.
- **Aucun résultat écrit à la main.** Le résultat d'un test vient de la CI, pour le commit de la version.
- **Un manque est écrit.** Un danger sans maîtrise et une exigence sans test figurent dans une liste à part.
- **Un identifiant est stable** et n'est jamais réutilisé, même après un retrait.

### 6. Éditions et citations

| Norme | Édition visée | État |
| --- | --- | --- |
| IEC 62304, cycle de vie du logiciel | 2006, avec l'amendement 1 de 2015 | édition en vigueur ; l'édition 2 est un projet, annoncé pour octobre 2028, qui remplacerait les trois classes |
| ISO 14971, gestion des risques | à fixer par la story 9 | à vérifier |
| IEC 62366-1, aptitude à l'utilisation | à fixer par la story 11 | à vérifier |
| IEC 81001-5-1, cybersécurité | à fixer par la story 10 | à vérifier |

- Une citation donne la norme, l'édition, le numéro et le titre de la clause, puis une explication avec nos mots. Le texte
  d'une norme n'est jamais reproduit.
- Un numéro de clause est **vérifié dans un exemplaire de la norme** avant d'être écrit comme un fait. Sinon il porte
  « à vérifier », et aucun document d'une version publiée n'en contient. Ni un autre projet, MduX compris, ni une page web ne
  valent vérification.
- Cette ADR ne cite donc aucun numéro de clause.
- L'arrivée d'une édition est une nouvelle version de cette ADR, avec l'écart constaté.

## Options écartées et motifs

- **Écrire le dossier sans déclarer d'usage prévu** : ne répond qu'au second cas de la définition ; WebFront resterait un
  SOUP par le premier.
- **Rester un SOUP assumé, avec une fiche d'évaluation** : bien moins coûteux, et c'est le repli si l'effort n'est pas tenu.
  Chaque fabricant devrait alors reconstituer exigences et modes de défaillance. La fiche reste un produit du dossier.
- **Viser la classe C d'emblée** : demande la conception détaillée de chaque unité avant qu'un seul élément soit utilisable.
- **Viser la classe A** : n'apporte presque rien à un fabricant dont l'interface contribue à une situation dangereuse.
- **Couvrir toute la bibliothèque** : l'environnement développeur et les outils d'agent exécutent du code choisi au moment de
  l'usage ; leurs risques n'ont pas à entrer dans un dispositif.
- **Commencer par le chemin HTML** : plus rapide et commun à tous les moteurs, mais un port de la boucle locale est
  joignable par les autres programmes de la machine.
- **Un dépôt séparé pour le dossier** : il divergerait du code, et une PR ne pourrait pas modifier les deux.

## Conséquences

- **Bénéfice :** un fabricant dispose d'un périmètre, de preuves et de limites écrits, qu'il conclue SOUP ou non.
- **Bénéfice :** exigences et modes de défaillance identifiés servent aussi aux applications qui n'ont rien de médical.
- **Coût accepté :** toute modification d'un élément du profil porte ses enregistrements. Le périmètre est fermé pour que ce
  coût ne s'étende pas au reste de la bibliothèque.
- **Coût accepté :** un engagement dans la durée. Un dossier qui n'est plus tenu est pire qu'un dossier absent : il doit
  être retiré par une décision, pas laissé à l'abandon.
- **Risque :** qu'un lecteur prenne le dossier pour une conformité. La section 2 s'applique à tout texte public, site et
  README compris.
- **Risque :** que les preuves rétrospectives soient jugées insuffisantes. Le dossier sert alors d'évaluation de SOUP.

## Prescriptions d'implémentation et de génération de code

- N'écrire nulle part que WebFront est conforme, certifié, validé, de classe B, ou qu'il n'est pas un SOUP.
- Avant de modifier un élément du profil, lire ses exigences et ses dangers ; les mettre à jour dans la même PR.
- Ne jamais inventer un numéro de clause, une date, un résultat de test ou un relecteur. Écrire « à vérifier » ou le manque.
- Ne pas ajouter au profil un élément par commodité : c'est une nouvelle version de cette ADR.
- Relier un test à une exigence selon l'[ADR-012](ADR-012-preuves-et-tests.md) ; un test qui ne fait que traverser le code
  ne vérifie pas l'exigence.

## Critères d'acceptation

1. Le profil existe, et une application qui le demande avec un élément exclu est refusée à la configuration (story 2).
2. Le registre existe et son contrôle échoue sur une exigence sans test (story 4).
3. Un premier élément du profil est tracé de ses exigences à ses résultats en CI (stories 5 et 6).
4. Les questions ouvertes ont une réponse, et la partie Linux de l'ADR-017 est acceptée.

L'usage prévu est déclaré au public après la relecture externe de la story 15, pas avant.

## Questions ouvertes

| Question | Proposition |
| --- | --- |
| Qui relit les exigences et les risques, avec quelle compétence et quelle indépendance ? | Une personne compétente en réglementaire, extérieure au développement, au plus tard pour la story 15 |
| Quels exemplaires des normes sont disponibles ? | IEC 62304 avant la story 4, les autres avant leur story |
| Dans quelle langue écrire le dossier ? | L'anglais, comme la documentation publique ; les ADR restent en français |

## Sources

- Épiques #1395 (dossier logiciel) et #1396 (internationalisation, première fonction enregistrée avant son code), #498.
- [Calendrier de l'édition 2 de l'IEC 62304](https://quickbirdmedical.com/en/news/iec-62304-edition-2-august-2026/), source
  secondaire consultée le 2027-01-01.
- Décisions liées : ADR-001, ADR-008, ADR-012, ADR-016, ADR-017, ADR-022, ADR-028, ADR-035.
