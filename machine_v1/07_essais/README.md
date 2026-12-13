# V1 · 07 · Essais, étalonnage et validation

Une fonction n'est **digne de confiance** que lorsqu'un essai documenté l'a démontrée. Cette section relie chaque essai aux exigences du [cahier des charges](../01_cahier_des_charges/README.md) : c'est la traçabilité exigence → essai → rapport.

| Dossier / fichier | Contenu |
|---|---|
| [`procedures/`](procedures/) | Modes opératoires réutilisables (étalonnages, essais standard) |
| `rapports/` | Un rapport par campagne d'essai : `AAAA-MM-JJ_ESS-xx_sujet.md` |
| `donnees/` | Données brutes (CSV exportés, mesures, photos d'oscilloscope) référencées par les rapports |
| [`modele_rapport_essai.md`](modele_rapport_essai.md) | Gabarit de rapport à copier |

## Plan de vérification

| Essai | Objet | Exigences couvertes | Procédure | Dernier résultat |
|---|---|---|---|---|
| ESS-01 | Sécurité électrique : continuité de la terre, isolement, fusible, séparation secteur et fluides | ES-07, ES-08 | Fiche d'essai final | — |
| ESS-02 | État sûr au démarrage, après une réinitialisation et après une coupure de courant | ES-01, ENF-02 | Fiche d'essai final | — |
| ESS-03 | Rails d'alimentation (12 V, 5 V, 3,3 V) et ventilateur | EF-09 | [Mise en service de la carte](../03_electrique/carte_de_controle/README.md#mise-en-service-dune-carte-neuve) | — |
| ESS-04 | Sorties 120 V : commande manuelle et horaires de circulation et d'éclairage | EF-07, EF-08, EF-15 | Fiche d'essai final | — |
| ESS-05 | Étalonnage et exactitude du pH | EF-01, EF-14 | [etalonnage_ph.md](procedures/etalonnage_ph.md) | — |
| ESS-06 | Étalonnage et exactitude de la conductivité, compensation en température | EF-02 | À rédiger | — |
| ESS-07 | Oxygène dissous et température de l'eau | EF-03, EF-04 | À rédiger | — |
| ESS-08 | Pompes doseuses : débit, répétabilité, temps cumulé, interverrouillages | EF-05, EF-06, ES-06 | [etalonnage_pompes_doseuses.md](procedures/etalonnage_pompes_doseuses.md) | — |
| ESS-09 | Protocole : commandes valides et invalides, arrêt général, perte puis retour du Wi-Fi | EF-11, ES-02, ES-03, ES-04 | À rédiger | — |
| ESS-10 | Écran local et interface web | EF-10, EF-13 | Fiche d'essai final | — |
| ESS-11 | Journalisation continue sur 7 jours sans perte de données | EF-12, ES-09 | À rédiger | — |
| ESS-12 | Délai de mélange après une dose, logique de correction | ES-05 | À rédiger | — |
| ESS-13 | Bruit sur les entrées analogiques pendant la commutation des pompes et des relais | EF-01, EF-02 | À rédiger | — |
| ESS-14 | Cycle de culture complet | ENF-01 | À rédiger | — |
| ESS-15 | Température et humidité dans le boîtier en fonctionnement | ENF-05 | À rédiger | — |

Mettre à jour la colonne *Dernier résultat* (✅ réussi, ❌ échoué, ⚠️ partiel) avec un lien vers le rapport.

## Principes
- **Garder les données brutes.** Un filtre ou un étalonnage peut masquer un problème du signal ; on conserve toujours la valeur brute à côté de la valeur traitée.
- **Comparer à une référence indépendante** : appareil portatif de pH ou de CE, éprouvette graduée, balance.
- **Répéter** : une mesure isolée ne prouve rien. Donner la moyenne, l'écart-type et le nombre d'essais.
- **Dater les étalonnages** : chaque coefficient est accompagné de sa date et du rapport qui l'a produit.
- **Noter les conditions** : température, version du micrologiciel, révision de la carte, état des sondes.

## Facteurs qui influencent la mesure (à documenter)
Temps de chauffe et de stabilisation des sondes, dérive sur plusieurs heures ou plusieurs jours, sensibilité à la température, encrassement et entretien des sondes, interférences entre les circuits de pH et de CE, bruit lors de la commutation des pompes et des relais.
