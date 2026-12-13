# Capteur PHEC 5-en-1 : câblage et protocole

Sources : le code ([`hc_phec`](hydro-node/lib/hydro_core/src/hc_phec.h), [`phec_service`](hydro-node/src/phec_service.cpp), [`rs485_transport`](hydro-node/src/rs485_transport.h)) et le [manuel V1.1](../06_BOM/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf).

## Câblage

Ce sont **deux électrodes** reliées au même transmetteur, et non une sonde unique.

| De | Vers | Remarque |
|---|---|---|
| Transmetteur `VCC`, `GND` | 12 V c.c. | Accepte 9 à 24 V. Masse commune avec le module RS485 |
| Transmetteur `A`, `B` | Module `A+`, `B−` | Paire torsadée |
| Module `VCC`, `GND` | **3,3 V** et masse de l'ESP32 | Jamais en 5 V : sa sortie enverrait 5 V à l'ESP32 |
| Module `TXD` | Broche d'émission de l'ESP32 | GPIO 23 sur la première machine, 18 sur `hydro-node2` |
| Module `RXD` | Broche de réception de l'ESP32 | GPIO 18 sur la première machine, 23 sur `hydro-node2` |
| Transmetteur `BNC` | Électrode de pH | |
| Transmetteur `T+`, `T−`, `C+`, `C−` | Électrode de conductivité | Contient aussi la sonde de température |
| Transmetteur `mA1`, `mA2` | Rien | Sorties 4–20 mA, inutilisées |

Le module change de sens tout seul : aucune broche de direction n'est à câbler.

**Pas de réponse ?** Vérifier, dans l'ordre : l'alimentation, l'inversion de A et B, la masse commune, puis l'ordre des deux broches (*Capteur PHEC → Communication → Câblage…*).

## Liaison

Modbus RTU, adresse **1**, **9600 bauds, 8 bits, sans parité, 1 bit d'arrêt** (valeurs d'usine, relues sur l'appareil). Le programme envoie une seule requête par seconde, pour les 5 valeurs, et attend la réponse au plus 300 ms.

| Registre | Grandeur | Conversion | Exemple |
|:-:|---|---|---|
| `0x0000` | pH | ÷ 100 | `0x02AE` → 6,86 |
| `0x0001` | Conductivité | en µS/cm (÷ 100 si K = 0,1) | `0x04D2` → 1234 µS/cm |
| `0x0002` | Température | entier **signé**, ÷ 10 | `0x00FF` → 25,5 °C |
| `0x0003` | TDS | ppm (÷ 100 si K = 0,1) | `0x0269` → 617 |
| `0x0004` | Salinité | ppm (÷ 100 si K = 0,1) | `0x0322` → 802 |

Le manuel ne dit pas à quelle température la conductivité est ramenée. Le programme l'affiche donc telle quelle, sans la présenter comme une valeur à 25 °C.

## Constante K

Aucun registre ne la donne : elle se lit sur l'étiquette de l'électrode et se confirme dans la page web. Les deux machines ont une électrode **K = 1,0**.

| Électrode | Plage | Exactitude annoncée |
|:-:|---|---|
| **K = 1** | 0 à 2,000 mS/cm | ±0,02 mS/cm |
| K = 10 | 0 à 20 mS/cm | ±0,20 mS/cm |

Avec K = 1, le programme **refuse toute cible de conductivité de 2 mS/cm ou plus**. C'est suffisant pour la laitue, pas pour des cultures plus exigeantes comme la tomate.

## Trames utiles

| Action | Trame |
|---|---|
| Lire les 5 valeurs | `01 03 00 00 00 05 85 C9` |
| ⚠️ Étalonner le pH à 4,00 | `01 06 00 6A 00 01 68 16` |
| ⚠️ Étalonner le pH à 6,86 | `01 06 00 6A 00 02 28 17` |
| ⚠️ Étalonner le pH à 9,18 | `01 06 00 6A 00 03 E9 D7` |
| ⚠️ Étalonner la conductivité | `01 06 00 7F 00 01 79 D2` |

Les trames ⚠️ modifient l'étalonnage **immédiatement**. La page web les envoie à votre place : *Capteur PHEC → Étalonnage*.

**Erreurs du manuel :** le CRC de son exemple de réponse est faux (`23 70` au lieu de `87 BC`), et son tableau des parités se contredit. Le programme refuse donc de régler une parité paire ou impaire.

## Étalonnage et entretien

| | pH | Conductivité (K = 1) |
|---|---|---|
| Avant la première utilisation | Tremper l'électrode 1 jour dans l'eau | Tremper au moins 1 h dans l'eau du robinet |
| Solutions | 4,00, puis 6,86, puis 9,18 | **1408 µS/cm** exactement |
| Fréquence | À fixer selon la dérive mesurée ([TEST-16](../07_tests/README.md)) | Environ tous les 3 mois |

Tout dosage est bloqué pendant un étalonnage, et jusqu'à ce qu'on confirme que les électrodes sont de retour dans le réservoir.
