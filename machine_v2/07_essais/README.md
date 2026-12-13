# V2 · 07 · Essais

Aucun essai réalisé pour l'instant. Les essais gardent les numéros de la V1, dont le [plan détaillé](../../machine_v1/07_essais/README.md) reste la référence. Les rapports vont dans `rapports/` et les données brutes dans `donnees/`, à partir du [modèle de rapport](../../machine_v1/07_essais/modele_rapport_essai.md).

## Premier essai : ESS-16, qualification du capteur PHEC 5-en-1

Cet essai vérifie l'exigence ENF-09 du [cahier des charges](../01_cahier_des_charges/README.md). **Le capteur n'est pas intégré à la machine avant de l'avoir réussi.**

### Étape 1 : reproduire le problème de la V1

Sur la V1, la mesure du pH était fortement perturbée dès que la sonde de conductivité était dans l'eau. C'est donc **le premier test à faire**, avant tout le reste :

1. Plonger **seulement l'électrode de pH** dans un bac de solution nutritive. Enregistrer 10 min.
2. Ajouter l'**électrode de conductivité** dans le même bac. Enregistrer 10 min.
3. La retirer. Enregistrer 10 min.
4. Refaire l'étape 2 avec les pompes doseuses et la circulation en marche.

| Condition | pH moyen | Écart-type | Écart avec l'étape 1 |
|---|--:|--:|--:|
| 1. pH seul | | | référence |
| 2. pH et conductivité | | | |
| 3. pH seul, retour | | | |
| 4. pH et conductivité, pompes en marche | | | |

**Critère proposé** : écart inférieur à 0,05 pH entre les conditions *(à valider)*. Le manuel annonce une isolation de l'alimentation et de la liaison RS485, mais ne dit pas clairement si les voies pH et conductivité sont isolées **entre elles**. Seul cet essai peut le confirmer.

### Étape 2 : qualité de mesure

| Test | Méthode | Donnée du fabricant | Cible |
|---|---|---|---|
| Exactitude du pH | Tampons 4,00 · 6,86 · 9,18 | ±0,02 | ±0,1 *(à valider)* |
| Exactitude de la CE | Solution étalon, puis une deuxième solution connue | ±1 % de la pleine échelle | ±5 % *(à valider)* |
| Température | Comparer à un thermomètre de référence | Non précisée | ±0,5 °C *(à valider)* |
| Répétabilité | 10 mesures, en retirant et en replaçant l'électrode | Non précisée | À fixer |
| Dérive du pH | Tampon 6,86 en continu pendant 7 jours | ≤ 0,02 par 24 h | À fixer |

Au pire, la dérive annoncée atteint 0,14 pH en 7 jours, soit plus que la cible de ±0,1. Prévoir un **étalonnage hebdomadaire** au début, puis l'espacer selon la dérive réelle.

### Étape 3 : communication
- 24 h de lecture à la fréquence prévue : compter les réponses absentes et les erreurs de CRC.
- Débrancher le capteur : la mesure doit devenir invalide, sans aucune dose.

## Suivi des autres essais

| Essai | Objet | Résultat V2 |
|---|---|---|
| ESS-01 | Sécurité électrique | — |
| ESS-02 | État sûr au démarrage | — |
| ESS-03 | Rails d'alimentation | — |
| ESS-04 | Sorties 120 V et horaires | — |
| ESS-05 | pH dans la machine | — |
| ESS-06 | Conductivité dans la machine | — |
| ESS-07 | Température (et oxygène dissous, selon PO-24) | — |
| ESS-08 | Pompes doseuses INTLLAB ([procédure V1](../../machine_v1/07_essais/procedures/etalonnage_pompes_doseuses.md) réutilisable) | — |
| ESS-09 | Protocole et perte de communication | — |
| ESS-10 | Interfaces locale et web | — |
| ESS-11 | Journalisation sur 7 jours | — |
| ESS-12 | Délai de mélange | — |
| ESS-13 | Bruit sur les mesures | — |
| ESS-14 | Cycle de culture complet | — |
| ESS-15 | Température et humidité du boîtier | — |
