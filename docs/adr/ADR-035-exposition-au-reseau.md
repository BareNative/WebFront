# ADR-035 : Exposer une application au réseau par une déclaration explicite

## Versions

| Version | Date | État | Auteur | Évolution | Révision Git |
| --- | --- | --- | --- | --- | --- |
| 1.0 | 2027-01-01 | Proposée | Ambroise Leclerc | Proposition initiale (#498) : ce que l'application déclare pour être jointe depuis une autre machine, qui peut se connecter, ce que le serveur refuse et l'adresse qu'il annonce. | Branche `498-adr-network-exposure` |
| 1.1 | 2027-01-01 | Acceptée | Ambroise Leclerc | Les quatre choix suivent les recommandations. Étape 1 réalisée (#498) : déclaration `WebFrontConfig::exposure`, refus à la construction, `Origin` exigée, contrôle de `Host`, adresse annoncée, constructeur hérité déprécié. L'appairage reste à faire. | Branche `498-network-exposure` |
| 1.2 | 2027-01-01 | Acceptée | Ambroise Leclerc | Étape 2 réalisée (#498) : l'appairage est un composant, `webfront::Pairing`, derrière une interface du cœur (`ClientGate`). Son périmètre et ses limites sont précisés. | Branche `498-pairing` |

## État et chronologie

**Proposée** puis **acceptée** le **2027-01-01** : le mainteneur a retenu l'option recommandée pour chacune des quatre
[questions](#décisions-du-mainteneur). Les étapes 1 et 2 sont réalisées ([guide](../NETWORK_EXPOSURE.md)) ; la
qualification sur un appareil ne l'est pas.

## Contexte

Un appareil sans écran (Jetson, i.MX, ESP32) n'a d'interface que dans le navigateur d'une autre machine. WebFront sait déjà
écouter ailleurs que sur la boucle locale, mais ses règles ont été écrites pour une application de bureau :
l'[ADR-008](ADR-008-contenu-de-confiance-et-origines.md) contrôle l'origine des pages, non l'identité des clients, et
l'[ADR-020](ADR-020-services-systeme.md) ne fait déclarer le transport que pour la lecture de fichiers.

État du code au commit `ac8aac10` :

| Constat | Vérification |
| --- | --- |
| `WebFrontConfig` écoute sur `127.0.0.1` ; le constructeur hérité `BasicWF(port, docRoot = ".")` écoute sur `0.0.0.0` et sert le répertoire courant. | Lecture de `WebFront.hpp` |
| Une connexion au pont sans en-tête `Origin` est admise par défaut (`allowMissingOrigin`), quel que soit `Host`. | Réponse 101 à une demande d'ouverture avec `Host: 192.168.1.20:9321` |
| Un client qui forge l'origine de la boucle locale est admis. | Réponse 101 avec `Origin: http://127.0.0.1:9321` |
| Le navigateur d'une autre machine est refusé tant que son origine n'est pas dans `bridgeAllowedOrigins`. | Réponse 403 avec `Origin: http://192.168.1.20:9321` |
| Une ressource HTTP est servie quel que soit `Host`. | Réponse 200 avec `Host: evil.example` |

Ces demandes ont été faites sur la boucle locale. Le serveur ne consulte l'adresse du client que pour
`trustLoopbackClients` : les réponses ne dépendent donc pas de la machine d'où vient la demande.

Deux conséquences :

- **Le défaut protège à l'envers.** Sur `0.0.0.0`, le navigateur légitime d'une autre machine est refusé, tandis qu'un
  programme du même réseau ouvre le pont et atteint toutes les fonctions C++ enregistrées sans exigence (`webfront::callers`).
- **Le DNS rebinding atteint les ressources, même sur la boucle locale.** Une page de `evil.example`, dont le nom est
  ensuite résolu en `127.0.0.1`, peut lire les fichiers servis comme les siens. Le pont lui reste fermé, son `Origin` étant étrangère.

## Décision

1. **La boucle locale reste le défaut.** Une application qui n'écoute que là n'a rien à déclarer. Seul le contrôle de `Host`
   s'y ajoute (question C) : il admet l'adresse d'écoute, et les noms de la boucle locale sur tout port, qu'un site étranger ne
   peut pas faire résoudre à sa place ; une redirection de port continue ainsi de fonctionner.
2. **L'exposition se déclare en une fois.** Une application est *exposée* si elle écoute hors de la boucle locale, ou si elle
   déclare des origines publiques, ce qui couvre un mandataire installé devant une écoute locale. Elle indique :
   - ses **origines publiques** (`https://panneau.exemple`, `http://192.168.1.20:8080`) ;
   - comment les **clients** sont admis (point 3) ;
   - comment le **transport** est protégé, avec le vocabulaire de `remoteFileTransport`, qui vaudrait alors pour toute
     l'application et non plus pour les seules lectures de fichiers.

   Une écoute hors de la boucle locale sans cette déclaration est refusée à la construction, avant l'ouverture du port, par un
   diagnostic qui nomme ce qui manque. La déclaration n'ouvre aucune lecture de fichier : `remoteFileTransport` en décide
   toujours, et ne peut pas la contredire.
3. **L'admission des clients n'a pas de valeur par défaut.** L'application choisit :

   | Choix | Ce que WebFront fait | Ce que l'intégrateur atteste |
   | --- | --- | --- |
   | `pairing` (étape 2) | Exige un appairage avant de servir les pages, les routes et le pont. | La personne qui lit le secret a le droit de se connecter. |
   | `byDeployment` | Ne vérifie aucune identité. | Un mandataire ou un VPN authentifie chaque client et l'écoute n'est pas joignable autrement. |
   | `anyone` | Ne vérifie aucune identité. | Toute machine du réseau peut appeler les fonctions enregistrées. |

4. **L'appairage.** Au démarrage, l'application tire un secret à usage unique de 256 bits. L'adresse annoncée le porte dans son
   fragment, que le navigateur n'envoie pas dans ses requêtes. Une page minimale l'échange contre un cookie `HttpOnly`,
   `SameSite=Strict`, et `Secure` en HTTPS. Le secret expire, les essais sont limités, et l'application peut en tirer un
   nouveau ou révoquer les clients. Le mécanisme reprend le secret à usage unique et le cookie de l'ADR-020 (règle 4), sous un
   autre nom et sans leur donner d'autorité nouvelle. Ce n'est pas un système de comptes : il ne distingue pas les personnes.
   - **Périmètre.** Tout navigateur s'appaire, même celui que l'application ouvre sur sa machine : l'adresse du client ne prouve
     rien. Seule une vue directe (ADR-017), qui ne traverse aucun réseau, en est dispensée.
   - **Livraison.** Le cœur ne connaît qu'une interface, `ClientGate`, interrogée avant les montages, les routes, les fichiers et le
     pont. Le secret, la page et les clients sont dans un composant (ADR-010) : le budget de l'ADR-016 ne change pas.
   - **Échange.** Il exige une `Origin` admise : un autre site ne peut ni appairer un visiteur ni épuiser les essais. `Secure` suit
     le schéma de cette origine, car un mandataire peut cacher le HTTPS que voit le navigateur.
   - **Révocation.** Elle refuse les demandes suivantes et ferme les ponts du client ; une réponse en cours d'envoi se termine.
5. **Une application exposée refuse davantage :**
   - une connexion au pont sans `Origin` ;
   - une requête, ressource ou pont, dont `Host` n'est ni une origine publique ni l'adresse locale de l'écoute ;
   - une origine autre que les siennes. Les origines publiques rejoignent celles du pont sans répétition dans
     `bridgeAllowedOrigins`.

   Ces contrôles arrêtent les navigateurs et les erreurs de configuration. Un client natif peut forger ces deux en-têtes : seuls
   l'appairage ou le déploiement l'arrêtent.
6. **Un client distant n'est jamais local.** `UI::isLocalClient()`, `callers::localView` et les services de l'ADR-020 ne
   changent pas, appairage ou non. `trustLoopbackClients` est refusé à une application exposée, car un mandataire local ferait
   passer tous ses clients pour locaux. L'environnement développeur, le MCP (ADR-025, ADR-030) et `allowPtyPages` restent
   réservés à la boucle locale.
7. **Le chiffrement se déclare, il ne se devine pas.** TLS intégré ([ADR-024](ADR-024-tls-integre.md)) ou mandataire. HTTP en
   clair reste possible par `plaintextAccepted`. Toute machine qui observe ce réseau lit alors les échanges et peut reprendre le
   cookie d'appairage. Hors de la boucle locale, une page en `http://` n'est pas non plus un contexte sécurisé : les API du navigateur
   réservées à ces contextes lui manquent.
8. **L'adresse annoncée est déclarée.** `HeadlessFrontend` ([ADR-007](ADR-007-frontends-explicites.md), 1.26) affiche les
   origines publiques. WebFront ne devine ni le nom ni l'adresse de la machine : plusieurs interfaces, un conteneur ou un
   mandataire rendraient la réponse fausse.
9. **Le constructeur hérité** `BasicWF(port, docRoot)` est marqué `[[deprecated]]`, puis écoute sur la boucle locale à la
   version majeure suivante.

## Décisions du mainteneur

| Question | Options | Choix et motif |
| --- | --- | --- |
| A. Écoute hors de la boucle locale sans déclaration | 1. avertir ; 2. **refuser à la construction** ; 3. servir les pages et fermer le pont | **2.** Un avertissement ne se lit pas sur un appareil sans écran. L'option 3 laisse une page qui ne fonctionne pas, sans dire pourquoi. Coût : les applications déjà exposées ajoutent une déclaration. |
| B. Authentification par WebFront | 1. aucune : mandataire ou application ; 2. **appairage facultatif** ; 3. comptes et mots de passe | **2.** L'option 1 impose un mandataire à un appareil isolé. L'option 3 ferait entrer le stockage de mots de passe et la gestion des droits dans la bibliothèque. L'appairage peut suivre dans une deuxième étape. |
| C. Contrôle de `Host` sur la boucle locale | 1. ne rien changer ; 2. **contrôler aussi** | **2.** C'est ce qui ferme le DNS rebinding pour les applications de bureau. Coût : un nom local propre (`monapp.localhost`, entrée de `hosts`) doit être déclaré. |
| D. Constructeur hérité | 1. le garder ; 2. **le déprécier, puis l'aligner** ; 3. l'aligner tout de suite | **2.** L'option 3 couperait sans prévenir une application qui compte sur l'écoute réseau. |

## Options écartées et motifs

- **Décider d'après l'adresse du client.** Un mandataire ou un tunnel local présente tous ses clients comme locaux ; l'ADR-020
  l'a déjà écarté.
- **Lire `Forwarded` ou `X-Forwarded-*`.** Tout client peut les écrire ; rien ne prouve qu'un mandataire de confiance les a posés.
- **Engendrer un certificat autosigné.** Le navigateur affiche un avertissement que l'on apprend à ignorer, sans que
  l'identité du serveur soit vérifiée.
- **Porter le secret d'appairage dans le chemin ou la requête.** Il resterait dans l'historique, les journaux et `Referer`.
- **Compter sur les seules origines.** Elles ne disent rien d'un client natif.

## Conséquences

- **Bénéfice :** une application n'est plus jointe depuis le réseau par oubli, et sa configuration dit qui peut l'appeler.
- **Coût accepté :** jusqu'à la version majeure suivante, le constructeur hérité écoute sur toutes les interfaces sans contrôle de
  `Host` ; seul l'avertissement du compilateur le signale.
- **Coût accepté :** rupture pour les applications déjà exposées, dont l'exemple de [SPACES](../SPACES.md). L'étape 1 doit
  paraître dans une version qui l'annonce comme telle.
- **Coût accepté :** la page et l'échange d'appairage sont du code sensible. Ils forment un composant (ADR-010), livré aux
  seules applications qui le demandent.
- **Coût accepté :** l'adresse annoncée porte un secret. Elle figure dans le journal d'un service, et dans la liste des
  processus si elle est donnée au navigateur du système. L'usage unique et l'expiration bornent ce risque sans le supprimer.
- **Coût accepté :** épuiser les essais retire les adresses en attente ; une machine du réseau peut ainsi gêner l'appairage.
- **Limite :** ni isolation d'une page de confiance (ADR-008), ni protection contre un déni de service, ni aptitude à une
  exposition directe à Internet.

## Étapes

1. *Réalisée.* Déclaration, refus à la construction, `Origin` exigée, contrôle de `Host`, adresse annoncée, dépréciation du
   constructeur hérité.
2. *Réalisée.* Appairage, éprouvé dans les navigateurs réels de la suite, sur la boucle locale.
3. Qualification sur un appareil joint depuis une autre machine, en HTTP accepté en clair et derrière un mandataire HTTPS.

## Critères d'acceptation

1. Les cinq constats du contexte deviennent des tests, avec les réponses voulues, et un contrôle positif pour chaque refus.
2. Une écoute sur `0.0.0.0` ou `::` sans déclaration lève à la construction, sans que le port ait été ouvert.
3. Un navigateur réel s'appaire, recharge la page et se reconnecte ; un secret déjà employé, expiré ou essayé trop souvent est
   refusé, comme un client révoqué.
4. Une application qui n'écoute que sur la boucle locale, jointe par son adresse ou par `localhost`, passe toutes les suites
   sans changement de configuration.
5. Les guides ne présentent aucune écoute réseau sans sa déclaration.

## Prescriptions d'implémentation et de génération de code

- Ne jamais élargir une écoute, une origine ou une admission pour faire fonctionner un exemple ou un test.
- Valider la déclaration avant toute ouverture de port, comme `ContentPolicy`.
- Ne journaliser ni le secret d'appairage ni le cookie ; les comparer en temps constant.
- Ne pas confondre admission et autorisation : une fonction sensible garde son exigence (`webfront::callers`).
- Ne pas annoncer un accès distant « sécurisé » : nommer ce qui est vérifié et ce qui est attesté.

## Sources et vérification

- [ADR-007](ADR-007-frontends-explicites.md), [ADR-008](ADR-008-contenu-de-confiance-et-origines.md),
  [ADR-020](ADR-020-services-systeme.md), [ADR-022](ADR-022-profils-et-niveaux-de-support.md),
  [ADR-024](ADR-024-tls-integre.md), [ADR-025](ADR-025-mcp-http-dans-l-application.md).
- [Politique de contenu](../CONTENT_POLICY.md), [TLS](../TLS.md), [espaces](../SPACES.md),
  [servir sans écran](../FRONTENDS.md#serving-without-a-screen).
- Code : [WebFront.hpp](../../include/webfront/WebFront.hpp), [ContentPolicy.hpp](../../include/webfront/ContentPolicy.hpp),
  [ReadBinding.hpp](../../include/webfront/ReadBinding.hpp), [Callers.hpp](../../include/webfront/Callers.hpp),
  [NetworkExposure.hpp](../../include/webfront/NetworkExposure.hpp), [Pairing.hpp](../../include/webfront/components/pairing/Pairing.hpp).
