# 07 · Tests et étalonnage

Une fonction est **digne de confiance** seulement quand un test documenté l'a démontrée. Chaque test est relié aux exigences du [cahier des charges](../01_cahier_des_charges/README.md).

| Dossier ou fichier | Contenu |
|---|---|
| [`procedures/`](procedures/) | Modes opératoires réutilisables |
| `rapports/` | Un rapport par test : `AAAA-MM-JJ_TEST-xx_sujet.md` |
| `donnees/` | Données brutes citées par les rapports |
| [`modele_rapport_test.md`](modele_rapport_test.md) | Modèle de rapport à copier |

## À faire en premier : TEST-16, le capteur PHEC

**À réussir avant d'activer le dosage automatique.**

### Étape 1 : reproduire le problème du premier prototype

Le pH y était fortement perturbé dès que la sonde de conductivité était dans l'eau. Vérifier que le nouveau capteur n'a pas ce défaut :

1. Plonger **seulement l'électrode de pH** dans un bac de solution nutritive. Relever pendant 10 min.
2. Ajouter l'**électrode de conductivité** dans le même bac. Relever pendant 10 min.
3. La retirer. Relever pendant 10 min.
4. Refaire l'étape 2 avec la circulation en marche.

| Condition | pH moyen | Écart-type | Écart avec la condition 1 |
|---|--:|--:|--:|
| 1. pH seul | | | référence |
| 2. pH et conductivité | | | |
| 3. pH seul, retour | | | |
| 4. pH et conductivité, circulation en marche | | | |

**Critère proposé** : écart inférieur à 0,05 pH *(à valider)*. La machine ne garde pas d'historique : noter les valeurs affichées par la page web, ou photographier le graphique.

### Étape 2 : qualité de mesure

Étalonner d'abord le capteur ([marche à suivre](../05_logiciel/capteur_phec_modbus.md#étalonnage-et-entretien)).

| Test | Méthode | Annoncé par le fabricant | Cible |
|---|---|---|---|
| Exactitude du pH | Tampons 4,00 · 6,86 · 9,18 | ±0,02 | ±0,1 *(à valider)* |
| Exactitude de la conductivité | Solution de 1408 µS/cm, puis une deuxième solution connue | ±1 % de la pleine échelle | ±5 % *(à valider)* |
| Température | Comparer à un thermomètre de référence | Non précisée | ±0,5 °C *(à valider)* |
| Répétabilité | 10 mesures, en retirant et en replaçant l'électrode | Non précisée | À fixer |
| Dérive du pH | Tampon 6,86 pendant 7 jours | ≤ 0,02 par 24 h | À fixer |

### Étape 3 : communication

- [x] Lecture continue sans erreur : 122 réponses valides sur 122 en 2 min (2026-11-21).
- [ ] La même chose pendant 24 h.
- [ ] Débrancher le capteur pendant une session, pompes hors tension : le dosage doit s'arrêter et rester bloqué jusqu'à **Acquitter**.

## Plan de tests

| Test | Objet | Exigences | Procédure | Résultat |
|---|---|---|---|---|
| TEST-01 | Sécurité électrique : terre, isolement, fusible, séparation du secteur et des fluides | ES-07, ES-08 | [Fiche de test final](../08_production/04_test_final.md) | — |
| TEST-02 | Sorties à l'arrêt au démarrage, après une réinitialisation et après une coupure. **Surveiller P3** (GPIO 15) | ES-01, ENF-02 | Fiche de test final | — |
| TEST-03 | Alimentations 12 V, 5 V et 3,3 V | | [Mise en service de la carte](../03_electrique/carte_de_controle/README.md#mise-en-service-dune-carte-neuve) | — |
| TEST-04 | Circulation et éclairage : commande et horaires | EF-07, EF-08 | Fiche de test final | — |
| TEST-05 | Exactitude du pH dans la machine | EF-01 | TEST-16, étape 2 | — |
| TEST-06 | Exactitude de la conductivité dans la machine | EF-02 | TEST-16, étape 2 | — |
| TEST-07 | Température de l'eau | EF-04 | TEST-16, étape 2 | — |
| TEST-08 | Pompes doseuses : correspondance avec les bornes, débit, répétabilité | EF-05, EF-06, ES-06 | [Étalonnage des pompes](procedures/etalonnage_pompes_doseuses.md) | — |
| TEST-09 | Commandes refusées, arrêt, perte puis retour du Wi-Fi | ES-02, ES-03, ES-04 | À rédiger | — |
| TEST-10 | Page web sur téléphone et sur ordinateur | EF-13 | Fiche de test final | — |
| TEST-11 | Journalisation sur un PC | EF-12, ES-09 | À rédiger, quand elle existera | — |
| TEST-12 | Délai de mélange après une dose | ES-05 | À rédiger | — |
| TEST-13 | Effet des pompes et des relais sur les mesures | ENF-10 | À rédiger | — |
| TEST-14 | Cycle de culture complet | ENF-01 | À rédiger | — |
| TEST-15 | Température et humidité du boîtier | ENF-05 | À rédiger | — |
| TEST-16 | Qualification du capteur PHEC | ENF-09, ENF-10 | Ci-dessus | Étape 3 commencée |

Résultat : ✅ réussi, ❌ échoué ou ⚠️ partiel, avec un lien vers le rapport.

## Règles

- Garder les données brutes à côté des valeurs traitées.
- Comparer à une référence indépendante : pH-mètre portatif, éprouvette graduée, balance.
- Répéter, puis donner la moyenne, l'écart-type et le nombre de mesures.
- Noter la date, la version du programme, la révision de la carte et la température.
