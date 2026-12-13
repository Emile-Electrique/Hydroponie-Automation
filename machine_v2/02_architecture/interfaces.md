# V2 · Interfaces

Source : [manuel du capteur PHEC 5-en-1, V1.1](../../11_references/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf). Les trames et les registres sont dans la [fiche Modbus](../05_logiciel/capteur_phec_modbus.md).

## 1. Bornes du transmetteur PHEC

| Bornier | Borne | Raccordement |
|---|---|---|
| Haut | `VCC`, `GND` | 12 V c.c. (plage 9 à 24 V, environ 25 à 35 mA) |
| Haut | `A`, `B` | Bus RS485 vers le module |
| Haut | `mA1+`, `mA1−` | Sortie 4–20 mA du pH (non utilisée, voir section 4) |
| Haut | `mA2+`, `mA2−` | Sortie 4–20 mA de la conductivité (non utilisée) |
| Bas | `BNC` | Électrode de pH |
| Bas | `T+`, `T−` | Sonde de température (NTC 10 kΩ), logée dans l'électrode de conductivité |
| Bas | `C+`, `C−` | Électrode de conductivité |

Ce sont donc **deux électrodes distinctes** reliées au même transmetteur, et non une sonde unique.

## 2. Module RS485 ↔ ESP32

| Module | Vers | Remarque |
|---|---|---|
| `VCC` | 3,3 V | **Vérifier que le module accepte 3,3 V** (PO-25). Alimenté en 5 V, il pourrait envoyer 5 V sur une broche de l'ESP32, qui ne les tolère pas. |
| `GND` | Masse de l'ESP32 | |
| `TXD`, `RXD` | UART de l'ESP32 | Le marquage varie d'un fabricant à l'autre. Sans réponse du capteur, inverser les deux fils. |
| `A`, `B` | `A`, `B` du transmetteur | Sans réponse, inverser A et B. |

Le module change de sens automatiquement : aucune broche de direction (DE/RE) n'est à piloter. Sur un câble court à 9600 bauds, la résistance de terminaison de 120 Ω n'est normalement pas nécessaire.

## 3. Broches proposées *(à valider)*

Si la [carte rév. A de la V1](../../machine_v1/02_architecture/interfaces.md) est réutilisée, deux broches libres du connecteur J8 suffisent, **sans modifier la carte** :

| Fonction | GPIO | Pourquoi |
|---|:-:|---|
| Réception (RX) | 33 | Ancienne entrée A3, sans résistance shunt, avec 3V3 et GND juste à côté |
| Émission (TX) | 21 | Sortie « R4 », en réserve sur la V1 |

Ne pas utiliser GPIO 34 (entrée seulement, shunt R11), GPIO 32 (shunt R14 au schéma) ni J2 (port série de la console).

## 4. Solution de secours : sorties 4–20 mA

Si la liaison RS485 posait problème, le transmetteur offre aussi deux sorties 4–20 mA. La formule du pH donnée par le manuel, `pH = 0,875 × I − 3,5` (I en mA), est la même que celle de la V1 : l'entrée A1 de la carte rév. A conviendrait sans changement.

## 5. Dosage

| Élément | Choix V2 | À confirmer |
|---|---|---|
| Pompes | INTLLAB, péristaltiques, 12 V c.c. | Courant et débit (PO-26). Les sorties de la carte rév. A sont prévues pour 2 A. |
| Tubes | Référence choisie | Diamètres et matériau (PO-26) |
