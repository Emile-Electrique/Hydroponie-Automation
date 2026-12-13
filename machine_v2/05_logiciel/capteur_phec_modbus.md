# Capteur PHEC 5-en-1 : fiche Modbus

Résumé du [manuel V1.1](../../11_references/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf) pour écrire le micrologiciel. Le câblage est dans les [interfaces](../02_architecture/interfaces.md).

## Liaison

Modbus RTU, adresse **1**, **9600 bauds, 8 bits, sans parité, 1 bit d'arrêt** (valeurs d'usine).

## Registres de mesure (lecture, fonction 03)

| Registre | Grandeur | Conversion | Exemple |
|:-:|---|---|---|
| `0x0000` | pH | valeur ÷ 100 | `0x02AE` → 6,86 |
| `0x0001` | Conductivité | directe, en µS/cm (÷ 100 avec une électrode K = 0,1) | `0x04D2` → 1234 µS/cm |
| `0x0002` | Température | entier **signé** ÷ 10 | `0x00FF` → 25,5 °C |
| `0x0003` | TDS | ppm | `0x0269` → 617 |
| `0x0004` | Salinité | ppm | `0x0322` → 802 |

Dans l'exemple du manuel, le TDS vaut 0,5 × CE et la salinité 0,65 × CE. Ce sont des **valeurs calculées à partir de la conductivité**, pas des mesures indépendantes : enregistrer la CE suffit.

## Trames utiles (adresse 1)

| Action | Trame à envoyer |
|---|---|
| Lire les 5 valeurs | `01 03 00 00 00 05 85 C9` |
| Retrouver l'adresse (un seul appareil sur le bus) | `FE 03 00 30 00 01 90 0A` |
| ⚠️ Étalonner le pH à 4,00 | `01 06 00 6A 00 01 68 16` |
| ⚠️ Étalonner le pH à 6,86 | `01 06 00 6A 00 02 28 17` |
| ⚠️ Étalonner le pH à 9,18 | `01 06 00 6A 00 03 E9 D7` |
| ⚠️ Étalonner la CE | `01 06 00 7F 00 01 79 D2` |

Les sommes CRC de ces trames ont été recalculées et sont exactes.

## Pièges à éviter

1. **L'exemple de réponse du manuel contient une erreur.** Pour `01 03 0A 02 AE 04 D2 00 FF 02 69 03 22`, le manuel donne le CRC `23 70`. Le bon est **`87 BC`**. Ne pas s'en servir tel quel pour valider le code.
2. **Les trames ⚠️ modifient l'étalonnage immédiatement.** Ne les envoyer que sur une action volontaire de l'utilisateur, jamais dans la boucle de mesure.
3. **La vitesse s'écrit en chiffres hexadécimaux.** 9600 bauds se code `0x9600`, et non 9600 en décimal (registre `0x0031`).
4. **Parité** (registre `0x0032`) : le manuel se contredit. Garder la valeur d'usine (0, sans parité).
5. **Réponse absente ou CRC faux** : marquer la mesure invalide et bloquer tout dosage automatique (ES-05). Ne jamais réutiliser la dernière valeur comme si elle était à jour.

## Étalonnage et entretien

| | pH | Conductivité |
|---|---|---|
| Avant la première utilisation | Tremper l'électrode 1 jour dans l'eau | Tremper au moins 1 h dans l'eau du robinet |
| Solutions | 4,00 · 6,86 · 9,18 | Selon l'électrode : K = 1 → **1408 µS/cm** ; K = 10 → **12,85 mS/cm** |
| Procédure | Rincer, plonger, attendre la stabilisation, envoyer la trame | Idem, après environ 1 min sans agitation |
| Fréquence | À fixer selon la dérive mesurée (ESS-16) | Environ tous les 3 mois |

La commande d'étalonnage de la CE ne transmet pas la valeur de la solution : il faut donc utiliser **exactement** celle prévue pour l'électrode.
