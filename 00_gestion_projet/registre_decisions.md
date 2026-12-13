# Registre des décisions

Chaque décision structurante (technique ou organisationnelle) est consignée ici, **avec sa justification**. Dans six mois, personne ne se souviendra pourquoi on a choisi un relais statique plutôt qu'un relais électromécanique. Ce registre, lui, s'en souviendra.

Une décision n'est jamais effacée : si on change d'avis, on ajoute une nouvelle décision qui **remplace** l'ancienne, et on change le statut de l'ancienne.

## Index

| ID | Date | Titre | Portée | Statut |
|---|---|---|---|---|
| DEC-001 | 2026-03 | ESP32 comme nœud de commande, ordinateur pour la supervision | V1 | À réévaluer pour la V2 |
| DEC-002 | 2026-03 | Mesure du pH par transmetteur industriel 4–20 mA | V1 | À réévaluer pour la V2 |
| DEC-003 | 2026-03 | Relais statiques pour les charges 120 V c.a. | V1 | À réévaluer pour la V2 |
| DEC-004 | 2026-04 | Sorties 12 V par MOSFET côté bas sur la carte de contrôle | V1 | À réévaluer pour la V2 |
| DEC-005 | 2026-03 | Automatisation introduite par étapes, en commençant par le mode supervisé | Projet | Acceptée |
| DEC-006 | 2026-12-13 | La machine est indépendante du projet de lampe | Projet | Acceptée |
| DEC-007 | 2026-12-13 | Dépôt en français, structuré par étapes d'ingénierie | Projet | Acceptée, complétée par DEC-008 |
| DEC-008 | 2026-12-13 | La V2 devient la version principale, la V1 reste modifiable | Projet | Acceptée |
| DEC-009 | 2026-12-13 | Entente entre collaborateurs | Projet | Acceptée, 4 points à préciser |
| DEC-010 | 2026-12-13 | Projet open source et dépôt public, jusqu'à une éventuelle incorporation | Projet | Acceptée, licence à choisir |

> **DEC-001 à DEC-005 ont été reconstituées après coup**, à partir des schémas et de l'ancien README. Leurs dates sont approximatives et leurs justifications restent à confirmer par Emile-Electrique.

---

## DEC-001 : ESP32 comme nœud de commande, ordinateur pour la supervision
- **Contexte** : il faut lire des capteurs, chronométrer des doses précises et offrir une interface riche avec historique.
- **Décision** : l'ESP32 commande directement le matériel et gère localement la durée des doses. Un ordinateur sur le réseau local héberge le serveur Python, la base de données et l'interface web.
- **Justification** : l'ESP32 réunit entrées analogiques, sorties numériques et Wi-Fi à faible coût, avec un écosystème mature. Une dose en cours ne dépend pas de la liaison réseau. L'ordinateur offre stockage et puissance de calcul, et l'interface peut évoluer sans reprogrammer l'ESP32.
- **Conséquences** : il faut définir un protocole de commandes clair ([interfaces](../machine_v1/02_architecture/interfaces.md)) et un comportement sûr en cas de perte de communication.

## DEC-002 : Mesure du pH par transmetteur industriel 4–20 mA
- **Contexte** : les modules pH bon marché à sortie tension dérivent et sont sensibles au bruit.
- **Décision** : utiliser un transmetteur de pH de type tableau (QiWei PH-110) à sortie 4–20 mA isolée, lue par l'ESP32 à travers une résistance de 150 Ω.
- **Justification** : la boucle de courant résiste au bruit et à la longueur de câble, la sortie isolée évite les boucles de masse avec les autres sondes, et l'afficheur local sert de mesure de référence indépendante.
- **Conséquences** : le transmetteur a sa propre alimentation secteur ; le coût est plus élevé qu'un module.

## DEC-003 : Relais statiques pour les charges 120 V c.a.
- **Décision** : relais statiques SSR-25 DA (commande 3–32 V c.c.) pour la pompe submersible et les deux voies d'éclairage.
- **Justification** : commande directe par une broche 3,3 V de l'ESP32, aucun contact mécanique qui s'use, commutation silencieuse, isolation entre la commande et le secteur.
- **Conséquences** : courant de fuite à l'état bloqué, à vérifier avec des charges de faible puissance. Dissipation thermique à considérer au-delà de quelques ampères.

## DEC-004 : Sorties 12 V par MOSFET côté bas sur la carte de contrôle
- **Décision** : 5 sorties à MOSFET canal N côté bas (CSD17318Q2) avec diodes de roue libre SS14 pour les 4 pompes doseuses et le ventilateur.
- **Justification** : solution simple, compacte et efficace pour des moteurs à courant continu de quelques centaines de milliampères. Les diodes protègent contre les surtensions inductives.

## DEC-005 : Automatisation introduite par étapes
- **Décision** : la machine démarre en mode supervisé (l'humain décide de chaque dose), et chaque niveau d'automatisation n'est activé qu'après validation du précédent (voir la phase 3 de la [feuille de route](feuille_de_route.md)).
- **Justification** : une erreur de capteur ou d'algorithme peut nuire aux plantes. Il faut connaître le comportement réel du système avant de lui confier des décisions.

## DEC-006 : La machine est indépendante du projet de lampe
- **Contexte** : le projet de lampe horticole à spectre dynamique est mené en parallèle et pourrait éclairer les cultures.
- **Décision** : la machine hydroponique est un projet distinct, avec son propre dépôt, sa propre nomenclature et ses propres finances. La lampe est un **instrument optionnel** : la machine doit fonctionner avec n'importe quel éclairage branché sur ses sorties.
- **Conséquences** : l'interface avec la lampe est décrite dans [interfaces.md](../machine_v1/02_architecture/interfaces.md#5-interface-avec-la-lampe-horticole-optionnelle) et la lampe n'apparaît dans la nomenclature qu'en option. Les dossiers hérités de la lampe ont été retirés du dépôt.

## DEC-007 : Dépôt en français, structuré par étapes d'ingénierie
- **Décision** : documentation en français, dossiers numérotés du besoin (`01`) jusqu'à la production (`08`), avec finances et journal dans le même dépôt.
- **Justification** : faciliter la collaboration au sein d'une équipe francophone et faire du dépôt une référence complète pour fabriquer une machine sur commande.

## DEC-008 : La V2 devient la version principale, la V1 reste modifiable
- **Contexte** : le projet a atteint la phase 2 de la feuille de route avec la V1. Ses instruments se sont révélés non fiables, de nouveaux ont été commandés et l'ensemble de la structure a évolué.
- **Décision** : passer à une V2, qui devient la version de travail. La V1 reste dans le dépôt et reste modifiable.
- **Justification** : les changements sont trop profonds pour être une simple révision de la V1, mais celle-ci garde sa valeur comme référence et comme base de départ.
- **Conséquences** : les sections techniques 01 à 07 existent dans [`machine_v1/`](../machine_v1/README.md) et dans [`machine_v2/`](../machine_v2/README.md). La gestion, la production, les finances, le journal et les références sont communs. Les choix techniques DEC-001 à DEC-004 sont à réévaluer pour la V2.

## DEC-009 : Entente entre collaborateurs
- **Contexte** : le projet réunit des amis et pourrait un jour générer des ventes.
- **Décision** : adopter les principes énoncés par Emile-Electrique, créateur du projet. Ils sont détaillés dans [équipe et rôles](equipe_et_roles.md#entente-entre-collaborateurs).
- **Conséquences** : les contributions financières sont suivies dans les [finances](../09_finances/README.md). Les heures ne comptent pas comme un apport tant que le système n'est pas profitable. Quatre points restent à préciser (PO-22).

## DEC-010 : Projet open source et dépôt public, jusqu'à une éventuelle incorporation
- **Décision** : le projet est open source et le dépôt est public, administré par Emile-Electrique. Lorsque les ventes justifieront l'autonomie du projet, il pourra être incorporé et le dépôt devenir privé. Ce n'est pas prévu à court terme.
- **Conséquences** :
  - Tout ce qui est dans le dépôt est visible par tous, y compris les montants et les reçus.
  - Il faut **ajouter une licence** (PO-17) : sans elle, le code est public, mais personne n'a légalement le droit de le réutiliser.
  - Rendre le dépôt privé plus tard **ne retire pas** les droits déjà accordés sur les versions publiées.
  - Comme chaque document appartient à son créateur, la future entreprise aura besoin de l'accord de chacun pour exploiter son travail (risque R-12).

---

## Gabarit

```markdown
## DEC-0xx : Titre court
- **Date** : AAAA-MM-JJ
- **Statut** : Proposée / Acceptée / Remplacée par DEC-0yy / Abandonnée
- **Contexte** : quel problème ou quelle contrainte impose une décision ?
- **Options envisagées** : A, B, C (avec avantages et inconvénients)
- **Décision** : ce qu'on retient.
- **Justification** : pourquoi cette option plutôt que les autres.
- **Conséquences** : ce que ça implique (coût, travail, risques, documents à mettre à jour).
```
