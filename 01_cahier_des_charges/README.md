# 01 · Cahier des charges

Ce que la machine doit faire, et où en est le [programme](../05_logiciel/README.md). Chaque exigence est démontrée par un [test](../07_tests/README.md).

**Dans le programme** : ✅ présent dans le code · 🟡 en partie · ❌ absent. « Présent » ne veut pas dire « testé » : voir le [plan de tests](../07_tests/README.md#plan-de-tests).

Les cibles marquées *(à valider)* sont des propositions, à confirmer en équipe.

## 1. Fonctions

| ID | Exigence | Cible | Dans le programme | Test |
|---|---|---|:-:|---|
| EF-01 | Mesurer le pH en continu | 0 à 14 ; ±0,1 pH après étalonnage *(à valider)* | ✅ | TEST-05 |
| EF-02 | Mesurer la conductivité | 0 à 2 mS/cm avec l'électrode actuelle (K = 1) ; ±5 % *(à valider)* | ✅ | TEST-06 |
| EF-03 | Mesurer l'oxygène dissous | **À décider** (PO-24) | ❌ | |
| EF-04 | Mesurer la température de l'eau | ±0,5 °C *(à valider)* | ✅ | TEST-07 |
| EF-05 | Commander 4 pompes doseuses séparément | Volume demandé ±5 % *(à valider)* | ✅ | TEST-08 |
| EF-06 | Suivre le temps de marche de chaque pompe et le contenu estimé de son flacon | | ✅ | TEST-08 |
| EF-07 | Commander la pompe de circulation | Marche ou arrêt | ✅ sans horaire | TEST-04 |
| EF-08 | Commander 2 lumières, chacune avec son horaire quotidien | Tout éclairage horticole 120 V | ✅ (hydro-node ; hydro-node2 n'a pas de relais de lumière) | TEST-04 |
| EF-12 | Enregistrer les mesures et les doses dans une archive | Export possible | 🟡 publication en direct seulement | TEST-11 |
| EF-13 | Offrir une page web : mesures, réglages, diagnostic | Téléphone et ordinateur, sans Internet | ✅ | TEST-10 |
| EF-14 | Conserver les étalonnages et les réglages après une coupure | | ✅ | TEST-02 |
| EF-16 | Corriger automatiquement le pH, entre un minimum et un maximum | | ✅ | TEST-14 |
| EF-17 | Corriger automatiquement la conductivité, selon une recette par phases | | ✅ | TEST-14 |
| EF-18 | Connaître le volume du réservoir | Saisi à la main ou mesuré | ✅ saisi ; 🟡 mesuré sur hydro-node2 (VL53L0X), étalonnage à faire | |

Retirées : EF-09 (ventilateur), EF-10 (écran en façade), EF-11 (serveur de supervision, remplacé par la page web de la machine) et EF-15 (fusionnée avec EF-08).

## 2. Sécurité

| ID | Exigence | Dans le programme | Test |
|---|---|:-:|---|
| ES-01 | Toutes les sorties sont à l'arrêt au démarrage | ✅ | TEST-02 |
| ES-02 | Toute dose est limitée en durée ; les commandes hors limites sont refusées | ✅ | TEST-09 |
| ES-03 | Un bouton arrête tout dosage immédiatement | ✅ | TEST-09 |
| ES-04 | Perdre le Wi-Fi ou fermer la page ne laisse jamais une pompe en marche | ✅ | TEST-09 |
| ES-05 | Aucune dose sur une mesure isolée, périmée ou invalide ; délai de mélange entre deux corrections | ✅ | TEST-12 |
| ES-06 | Deux pompes doseuses ne tournent jamais en même temps | ✅ | TEST-08 |
| ES-07 | Les parties métalliques accessibles sont à la terre ; l'entrée secteur a un fusible | Matériel | TEST-01 |
| ES-08 | Le secteur est séparé des fluides et protégé des éclaboussures | Matériel | TEST-01 |
| ES-09 | Chaque dose est inscrite dans un registre | 🟡 8 dernières actions | TEST-11 |

## 3. Qualité

| ID | Exigence | Cible |
|---|---|---|
| ENF-01 | Fonctionner pendant un cycle de culture complet | ≥ 60 jours sans intervention sur l'électronique *(à valider)* |
| ENF-02 | Redémarrer seule après une coupure de courant, sans dose intempestive | |
| ENF-03 | Remplacer vite une pompe ou une électrode | < 15 min, outils courants *(à valider)* |
| ENF-04 | Connexions externes identifiées, détrompées et solides | |
| ENF-05 | Résister au milieu humide d'un local de culture | 10 à 35 °C, humidité ≤ 85 % *(à valider)* |
| ENF-06 | Pouvoir assembler une machine à partir de ce dépôt seul | |
| ENF-07 | Maîtriser le coût matériel | À fixer ([coût de revient](../09_finances/cout_de_revient.md)) |
| ENF-09 | Qualifier chaque instrument face à une référence indépendante | TEST-16 |
| ENF-10 | Une électrode, une pompe ou un relais ne perturbe pas les mesures | Écart de pH < 0,05 *(à valider, TEST-16)* |

## 4. Contraintes

| ID | Contrainte |
|---|---|
| C-01 | Alimentation 120 V c.a., 60 Hz |
| C-02 | Composants disponibles chez des distributeurs courants |
| C-03 | Certification électrique obligatoire avant toute vente (risque R-03 du [registre](../00_gestion_projet/registre_risques.md)) |

## 5. Acceptation d'une machine livrée

1. Tous les points de la [fiche de test final](../08_production/04_test_final.md) sont conformes.
2. Les exigences de sécurité ES-01 à ES-09 sont vérifiées.
3. Son [dossier](../08_production/dossiers_machines/README.md) est complet.

**À trancher** : le support de culture fait-il partie de la machine (PO-21) ?
