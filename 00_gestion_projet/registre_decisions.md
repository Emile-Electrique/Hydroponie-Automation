# Registre des décisions

Chaque décision structurante (technique ou organisationnelle) est consignée ici, **avec sa justification**. Dans six mois, personne ne se souviendra pourquoi on a choisi un relais statique plutôt qu'un relais électromécanique. Ce registre, lui, s'en souviendra.

Une décision n'est jamais effacée : si on change d'avis, on ajoute une nouvelle décision qui **remplace** l'ancienne, et on change le statut de l'ancienne.

## Index

| ID | Date | Titre | Statut |
|---|---|---|---|
| DEC-001 | 2026-03 | ESP32 comme nœud de commande, ordinateur pour la supervision | Remplacée par DEC-014 |
| DEC-002 | 2026-03 | Mesure du pH par transmetteur industriel 4–20 mA | Remplacée par DEC-011 |
| DEC-003 | 2026-03 | Relais statiques pour les charges 120 V c.a. | Acceptée |
| DEC-004 | 2026-04 | Sorties 12 V par MOSFET côté bas sur la carte de contrôle | Acceptée |
| DEC-005 | 2026-03 | Automatisation introduite par étapes | Acceptée |
| DEC-007 | 2026-12-13 | Dépôt en français, structuré par étapes d'ingénierie | Acceptée |
| DEC-008 | 2026-12-13 | Dépôt séparé en deux versions de la machine | Remplacée par DEC-013 |
| DEC-009 | 2026-12-13 | Entente entre collaborateurs | Acceptée |
| DEC-010 | 2026-12-13 | Projet open source et dépôt public, jusqu'à une éventuelle incorporation | Acceptée |
| DEC-011 | 2026-10 | Capteur intégré PHEC 5-en-1 en RS485 | Acceptée, à valider par TEST-16 |
| DEC-012 | 2026-12-13 | Licence MIT | Acceptée |
| DEC-013 | 2026-12-13 | Un seul projet actif, le premier prototype est archivé | Acceptée |
| DEC-014 | 2026-09 | L'ESP32 est autonome et sert lui-même sa page web | Acceptée |
| DEC-015 | 2026-12-13 | Section « architecture » de retour, écrite à partir du code | Acceptée |

> **DEC-001 à DEC-005 et DEC-014 ont été reconstituées après coup**, à partir des schémas, de l'ancien README et du code. Leurs dates sont approximatives et leurs justifications restent à confirmer par Emile-Electrique. Le numéro DEC-006 a été retiré et n'est pas réutilisé.

---

## DEC-001 : ESP32 comme nœud de commande, ordinateur pour la supervision
- **Contexte** : il faut lire des capteurs, chronométrer des doses précises et offrir une interface riche avec historique.
- **Décision** : l'ESP32 commande directement le matériel et gère localement la durée des doses. Un ordinateur sur le réseau local héberge le serveur Python, la base de données et l'interface web.
- **Justification** : l'ESP32 réunit entrées analogiques, sorties numériques et Wi-Fi à faible coût, avec un écosystème mature. Une dose en cours ne dépend pas de la liaison réseau. L'ordinateur offre stockage et puissance de calcul, et l'interface peut évoluer sans reprogrammer l'ESP32.
- **Suite** : remplacée par DEC-014, l'ESP32 n'a plus besoin de l'ordinateur.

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
- **Décision** : 5 sorties à MOSFET canal N côté bas (CSD17318Q2) avec diodes de roue libre SS14 pour les 4 pompes doseuses, plus une sortie libre.
- **Justification** : solution simple, compacte et efficace pour des moteurs à courant continu de quelques centaines de milliampères. Les diodes protègent contre les surtensions inductives.

## DEC-005 : Automatisation introduite par étapes
- **Décision** : la machine démarre en mode supervisé (l'humain décide de chaque dose), et chaque niveau d'automatisation n'est activé qu'après validation du précédent (voir la phase 3 de la [feuille de route](feuille_de_route.md)).
- **Justification** : une erreur de capteur ou d'algorithme peut nuire aux plantes. Il faut connaître le comportement réel du système avant de lui confier des décisions.

## DEC-007 : Dépôt en français, structuré par étapes d'ingénierie
- **Décision** : documentation en français, dossiers numérotés du besoin (`01`) jusqu'à la production (`08`), avec les finances et le log dans le même dépôt.
- **Justification** : faciliter la collaboration au sein d'une équipe francophone et faire du dépôt une référence complète pour fabriquer une machine sur commande.

## DEC-008 : Dépôt séparé en deux versions de la machine
- **Décision** : garder deux dossiers complets, un pour le premier prototype et un pour la machine en cours.
- **Suite** : remplacée le jour même par DEC-013. La moitié des pages étaient en double et on ne savait plus laquelle croire.

## DEC-009 : Entente entre collaborateurs
- **Contexte** : le projet réunit des amis et pourrait un jour générer des ventes.
- **Décision** : adopter les principes énoncés par Emile-Electrique, créateur du projet. Ils sont détaillés dans [équipe et rôles](equipe_et_roles.md#entente-entre-collaborateurs).
- **Conséquences** : les contributions financières sont suivies dans les [finances](../09_finances/README.md). Les heures ne comptent pas comme un apport tant que le système n'est pas profitable.

## DEC-010 : Projet open source et dépôt public, jusqu'à une éventuelle incorporation
- **Décision** : le projet est open source et le dépôt est public, administré par Emile-Electrique. Lorsque les ventes justifieront l'autonomie du projet, il pourra être incorporé et le dépôt devenir privé. Ce n'est pas prévu à court terme.
- **Conséquences** :
  - Tout ce qui est dans le dépôt est visible par tous, y compris les montants et les reçus.
  - La licence retenue est la licence MIT (DEC-012).
  - Rendre le dépôt privé plus tard **ne retire pas** les droits déjà accordés sur les versions publiées.
  - Comme chaque document appartient à son créateur, la future entreprise aura besoin de l'accord de chacun pour exploiter son travail (risque R-12).

## DEC-011 : Capteur intégré PHEC 5-en-1 en RS485
- **Contexte** : sur le premier prototype, la mesure du pH était fortement perturbée dès que la sonde de conductivité était dans l'eau. Les deux appareils étaient séparés et partageaient la même solution.
- **Décision** : utiliser un seul transmetteur pour le pH, la conductivité et la température, le PHEC 5-en-1, relié à l'ESP32 par un module RS485.
- **Justification** : un appareil conçu pour mesurer les deux grandeurs ensemble devrait éviter cette interférence. Le manuel annonce une alimentation et une liaison RS485 isolées. La liaison numérique supprime aussi les erreurs de conversion analogique de l'ESP32.
- **Conséquences** :
  - Le capteur n'occupe que 2 broches ([câblage](../05_logiciel/capteur_phec_modbus.md#câblage)).
  - L'absence d'interférence reste **à prouver** : c'est la première étape de [TEST-16](../07_tests/README.md).
  - Une seule panne fait perdre toutes les mesures (risque R-13).
  - Ce capteur ne mesure pas l'oxygène dissous (PO-24).

## DEC-012 : Licence MIT
- **Contexte** : le projet est open source (DEC-010), mais n'avait pas de licence.
- **Décision** : publier le contenu du dépôt sous [licence MIT](../LICENSE).
- **Justification** : licence simple et permissive, déjà utilisée par Emile-Electrique pour son dépôt KiCad. Elle permettra aussi à une future entreprise de réutiliser le travail de chacun.
- **Conséquences** : chaque contributeur garde ses droits d'auteur et publie sa contribution sous MIT. Ce qui est publié sous cette licence le reste, même si le dépôt devient privé. Les fiches techniques des fabricants ne sont pas couvertes.

## DEC-013 : Un seul projet actif, le premier prototype est archivé
- **Contexte** : séparer le dépôt en deux versions (DEC-008) créait des pages en double. La section « architecture » décrivait un système imaginé, qui ne correspondait pas au programme.
- **Décision** : garder un seul projet, sans numéro de version. Ce qui ne sert plus va dans les [archives](../archives/README.md). La section « architecture » est supprimée.
- **Conséquences** : le fonctionnement de la machine se décrit dans la [section logicielle](../05_logiciel/README.md), **à partir du code**. Si la page et le code se contredisent, le code a raison.

## DEC-014 : L'ESP32 est autonome et sert lui-même sa page web
- **Contexte** : DEC-001 prévoyait un ordinateur pour la page web, l'historique et les décisions.
- **Décision** : l'ESP32 prend toutes les décisions, chronomètre les doses et sert la page web. Un PC peut recevoir les mesures en MQTT, mais il est facultatif.
- **Justification** : fermer la page, perdre le réseau ou éteindre l'ordinateur n'arrête pas la machine.
- **Conséquences** : la machine ne garde pas d'historique des mesures. Remplace DEC-001.

## DEC-015 : Section « architecture » de retour, écrite à partir du code
- **Contexte** : DEC-013 avait supprimé cette section, parce qu'elle décrivait un système imaginé.
- **Décision** : la recréer avec deux documents : l'[architecture du système](../02_architecture/README.md), pour un lecteur technique, et le [manuel d'utilisation](../02_architecture/manuel_utilisation.md), pour tout le monde.
- **Conséquences** : chaque affirmation doit se vérifier dans le code ou dans la page web. Quand l'un des deux change, ces documents changent dans la même Pull Request.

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
