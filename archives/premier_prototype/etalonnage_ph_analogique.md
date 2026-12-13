# Étalonnage du pH analogique (premier prototype)

> Document archivé : il concerne l'ancien transmetteur PH-110. Le capteur actuel s'étalonne depuis la page web, voir sa [fiche](../../05_logiciel/capteur_phec_modbus.md#étalonnage-et-entretien).

La chaîne de mesure comporte deux étages à étalonner **séparément** :
1. l'**électrode et le transmetteur** PH-110, qui convertissent le pH en courant de 4 à 20 mA ;
2. l'**entrée A1 de la carte**, qui convertit ce courant en tension, puis en valeur numérique.

Les séparer permet de savoir, en cas d'écart, si le problème vient de la sonde ou de l'électronique.

## Partie A : entrée analogique de la carte (une fois par carte)

**Matériel** : source de courant 4–20 mA (calibrateur de boucle), ou alimentation et résistance variable avec un ampèremètre en série.

1. Injecter successivement 4, 8, 12, 16 et 20 mA dans l'entrée A1.
2. Pour chaque point, relever : courant de référence, tension mesurée au multimètre aux bornes de R11, valeur brute de l'ADC (moyenne de 100 lectures).
3. Calculer la droite de régression *I = a × ADC + b*, ainsi que l'erreur maximale.
4. Enregistrer *a* et *b* dans la configuration ; joindre les données au rapport.

| I réf. (mA) | V R11 (V) | ADC brut (moyenne) | I calculé (mA) | Écart (mA) |
|--:|--:|--:|--:|--:|
| 4 | | | | |
| 8 | | | | |
| 12 | | | | |
| 16 | | | | |
| 20 | | | | |

## Partie B : électrode et transmetteur (périodique)

**Matériel** : solutions tampons pH 4,00, 6,86 et 9,18 (celles prévues par le transmetteur), eau distillée pour le rinçage, papier absorbant.

1. Laisser le transmetteur sous tension au moins 15 minutes.
2. Rincer l'électrode, l'éponger sans frotter, la plonger dans le tampon 6,86.
3. Attendre la stabilisation (noter le temps nécessaire), puis lancer l'étalonnage du point neutre dans le menu du PH-110.
4. Rincer, puis répéter avec le tampon 4,00 (et 9,18 si l'étalonnage à 3 points est utilisé).
5. **Vérification** : replonger dans chaque tampon et relever le pH affiché par le transmetteur **et** le pH calculé par la machine. Les deux doivent concorder.
6. Comparer avec un pH-mètre portatif dans la solution du réservoir.

| Tampon | pH affiché par le PH-110 | pH calculé par la machine | Courant (mA) | Temps de stabilisation |
|--:|--:|--:|--:|--:|
| 4,00 | | | | |
| 6,86 | | | | |
| 9,18 | | | | |

## Critères d'acceptation (à valider)
- Écart entre la machine et la valeur du tampon ≤ 0,1 pH.
- Écart entre la machine et l'afficheur du PH-110 ≤ 0,05 pH.

## Fréquence conseillée
Partie A : à la mise en service de chaque carte. Partie B : toutes les 2 à 4 semaines, et après chaque nettoyage ou remplacement de l'électrode. Entre deux utilisations, conserver l'électrode humide (solution de KCl), jamais à sec ni dans l'eau distillée.
