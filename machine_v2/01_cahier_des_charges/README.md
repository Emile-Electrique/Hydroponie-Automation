# V2 · 01 · Cahier des charges

Le cahier des charges dit **ce que la machine doit faire**, sans dire comment. Chaque exigence porte un identifiant, une méthode de vérification et un lien vers l'essai qui la démontre ([07_essais](../07_essais/README.md)). C'est cette traçabilité qui permet d'affirmer qu'une machine est conforme avant de la livrer.

> **Document de travail, repris de la V1.** Les besoins restent les mêmes, donc les exigences gardent leurs identifiants. Ce qui change par rapport à la V1 : les cibles liées à un capteur précis ont été retirées, et la fiabilité des instruments devient une exigence (ENF-09). À réviser en équipe. Le document d'origine reste dans [machine_v1](../../machine_v1/01_cahier_des_charges/README.md).

> Les valeurs cibles marquées *(à valider)* sont des propositions de départ. L'équipe les confirme ou les ajuste, et consigne le choix dans le [registre des décisions](../../00_gestion_projet/registre_decisions.md).

## 1. Contexte et problématique

En hydroponie, les plantes poussent dans une solution nutritive plutôt que dans la terre. La qualité de cette solution détermine la santé de la culture. Les grandeurs clés sont :

- le **pH**, qui conditionne l'assimilation des nutriments (zone usuelle : 5,5 à 6,5) ;
- la **conductivité électrique (CE)**, qui reflète la concentration totale en sels nutritifs ;
- l'**oxygène dissous (OD)**, nécessaire à la respiration des racines ;
- la **température** de l'eau, qui influence les trois grandeurs précédentes et la santé des racines.

Ces grandeurs dérivent continuellement : les plantes consomment l'eau et les nutriments, et le pH remonte ou descend. Corriger à la main demande des mesures fréquentes, des dosages approximatifs et une rigueur difficile à maintenir sur un cycle de culture complet.

## 2. Objectifs

1. Surveiller en continu le pH, la CE, l'OD et la température de la solution.
2. Corriger la solution par petites doses répétables de nutriments et de correcteurs de pH.
3. Commander la circulation de l'eau et l'éclairage selon des horaires.
4. Centraliser mesures, commandes et états sur une interface web, avec historique.
5. Établir des procédures d'étalonnage des capteurs et des pompes.
6. Enregistrer le comportement du système sur des cycles de culture complets.
7. Évoluer progressivement de la commande manuelle vers la régulation en boucle fermée.
8. Comparer les stratégies de régulation automatique à la conduite manuelle, et détecter les dérives de la solution avant qu'elles ne nuisent aux plantes.
9. À terme : pouvoir **fabriquer et vendre** la machine à partir de la documentation de ce dépôt.

## 3. Parties prenantes

| Partie prenante | Attentes principales |
|---|---|
| Équipe de projet | Plateforme d'apprentissage et d'expérimentation, documentation claire, coûts maîtrisés |
| Utilisateur (cultivateur) | Culture plus stable, moins de manipulations, interface simple, alertes en cas de problème |
| Client acheteur | Machine fiable, sûre, certifiée, livrée avec manuel et garantie |
| Responsable du local d'installation | Sécurité électrique, aucun dégât d'eau |

## 4. Exigences fonctionnelles

Méthodes de vérification : **E** = essai, **I** = inspection, **A** = analyse, **D** = démonstration.

| ID | Exigence | Cible | Vérif. | Essai |
|---|---|---|:-:|---|
| EF-01 | Mesurer le pH de la solution en continu | Plage 0–14 ; exactitude ±0,1 pH après étalonnage *(à valider)* | E | ESS-05 |
| EF-02 | Mesurer la conductivité électrique | Plage 0–5 mS/cm ; exactitude ±5 % après étalonnage *(à valider : aucune électrode du capteur choisi ne respecte les deux, PO-23)* | E | ESS-06 |
| EF-03 | Mesurer l'oxygène dissous | **À décider** : le capteur 5-en-1 ne mesure pas cette grandeur (PO-24) | E | ESS-07 |
| EF-04 | Mesurer la température de l'eau | Exactitude ±0,5 °C *(à valider)* | E | ESS-07 |
| EF-05 | Commander 4 pompes doseuses de façon indépendante, pour une durée demandée | Résolution 10 ms ; répétabilité du volume ±5 % *(à valider)* | E | ESS-08 |
| EF-06 | Cumuler le temps de marche de chaque pompe, avec remise à zéro individuelle | Écart < 1 % sur 100 doses | E | ESS-08 |
| EF-07 | Commander la pompe de circulation 120 V c.a. manuellement et selon un horaire | | D | ESS-04 |
| EF-08 | Commander 2 voies d'éclairage indépendantes, chacune avec son horaire quotidien | | D | ESS-04 |
| EF-09 | Commander le ventilateur du boîtier | | D | ESS-03 |
| EF-10 | Afficher localement les mesures principales | Écran en façade | D | ESS-10 |
| EF-11 | Échanger commandes et télémétrie avec l'ordinateur de supervision sur le réseau local | Protocole documenté ([interfaces](../02_architecture/README.md)) | E | ESS-09 |
| EF-12 | Enregistrer et horodater mesures (brutes et converties), commandes, doses, changements d'étalonnage et alarmes | Export CSV | E | ESS-11 |
| EF-13 | Offrir une interface web : mesures en direct, commandes, horaires, graphiques historiques, diagnostic | | D | ESS-10 |
| EF-14 | Stocker les coefficients d'étalonnage de chaque capteur et de chaque pompe, avec leur date | | I | ESS-05 |
| EF-15 | Fonctionner avec n'importe quel éclairage horticole branché sur ses sorties | | D | ESS-04 |

## 5. Exigences de sécurité

| ID | Exigence | Vérif. | Essai |
|---|---|:-:|---|
| ES-01 | Toutes les sorties sont à l'arrêt au démarrage et après une réinitialisation | E | ESS-02 |
| ES-02 | Toute dose est limitée à une durée maximale configurable ; les commandes mal formées ou hors limites sont rejetées | E | ESS-09 |
| ES-03 | Une commande d'arrêt général coupe immédiatement toutes les sorties | E | ESS-09 |
| ES-04 | En cas de perte de communication, aucune nouvelle dose n'est lancée et l'état reste sûr | E | ESS-09 |
| ES-05 | Aucune dose automatique ne se fonde sur une mesure isolée non confirmée ; un délai de mélange est imposé entre deux corrections | A, E | ESS-12 |
| ES-06 | Les fluides incompatibles (pH+ et pH−, nutriments A et B concentrés) ne sont jamais dosés en même temps | E | ESS-08 |
| ES-07 | Toute partie métallique accessible est mise à la terre ; l'entrée secteur est protégée par un fusible | I, E | ESS-01 |
| ES-08 | Les circuits secteur sont physiquement séparés des fluides et protégés contre les éclaboussures | I | ESS-01 |
| ES-09 | Chaque dose est journalisée (pompe, durée, origine de la commande) | I | ESS-11 |

## 6. Exigences non fonctionnelles

| ID | Exigence | Cible | Vérif. |
|---|---|---|:-:|
| ENF-01 | Fonctionnement continu sur un cycle de culture complet | ≥ 60 jours sans intervention sur l'électronique *(à valider)* | E |
| ENF-02 | Redémarrage automatique après une coupure de courant, sans action intempestive | | E |
| ENF-03 | Maintenance : une pompe ou une sonde se remplace rapidement | < 15 min, outils courants *(à valider)* | D |
| ENF-04 | Connexions externes identifiées, détrompées et maintenues mécaniquement | | I |
| ENF-05 | Fonctionnement en milieu humide (local de culture) | 10–35 °C, humidité ≤ 85 % *(à valider)* | E |
| ENF-06 | Reproductibilité : une personne formée assemble une machine à partir du dépôt seul | | D |
| ENF-07 | Coût matériel unitaire maîtrisé | Cible à fixer ([coût de revient](../../09_finances/cout_de_revient.md)) | A |
| ENF-08 | Valeurs brutes des capteurs toujours accessibles, en plus des valeurs converties | | I |
| ENF-09 | **Fiabilité des instruments** : chaque instrument est qualifié sur banc, face à une référence indépendante, avant d'être intégré à la machine | Exactitude, répétabilité et dérive à fixer par instrument *(essai ESS-16)* | E |
| ENF-10 | **Absence d'interférence** : la présence d'une sonde dans la solution, ou la marche des pompes, ne modifie pas la mesure des autres | Écart de pH < 0,05 *(à valider, essai ESS-16)* | E |

## 7. Contraintes

| ID | Contrainte |
|---|---|
| C-01 | Alimentation 120 V c.a., 60 Hz (Amérique du Nord) |
| C-02 | Réservoir de référence : 100 L *(valeur de la V1, à confirmer)* |
| C-03 | Composants disponibles chez des distributeurs grand public ou électroniques |
| C-04 | Certification électrique obligatoire avant toute vente (voir le risque R-03 dans le [registre des risques](../../00_gestion_projet/registre_risques.md)) |
| C-05 | Budget du projet : voir [finances](../../09_finances/README.md) |

## 8. Hors du périmètre

- Le protocole agronomique (choix des cultures, recettes de nutriments) : la machine l'exécute, mais ne le définit pas.
- ~~Le support de culture~~ : hors du périmètre en V1, mais le modèle v5 de la V2 l'inclut. **À trancher** (PO-21).

## 9. Critères d'acceptation d'une machine livrée

Une machine est **acceptée** pour expédition lorsque :
1. tous les essais de la [fiche d'essai final](../../08_production/04_essai_final.md) sont réussis ;
2. les exigences de sécurité ES-01 à ES-09 sont vérifiées ;
3. le dossier de la machine (numéro de série, nomenclature telle que construite, résultats d'essai) est complet dans [08_production/dossiers_machines](../../08_production/dossiers_machines/).
