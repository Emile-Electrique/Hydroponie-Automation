# Capteur de niveau VL53L0X : branchement

Module VL53L0X (télémètre à temps de vol, I²C) de la cuve « Solution nutritive » de **hydro-node2**. Il est relié à la carte de contrôle (rév. A), sur les bornes de l'ancien en-tête d'écran, et pointe vers le bas, vers la surface du liquide. Branchement en place au 2026-12-15, vérifié sur la machine le 2026-12-16.

## Correspondance des fils

| Fil | Broche du module | Borne de la carte (sérigraphie) | GPIO de l'ESP32 | Rôle |
|---|---|:-:|:-:|---|
| Rouge | VCC | **Vcc** | — (3,3 V) | Alimentation |
| Noir | GND | **GND** | — (0 V) | Masse |
| Jaune | SDA | **R4** | 21 | Données I²C |
| Vert | SCL | **DC** | 22 | Horloge I²C |
| Mauve | XSHUT | **RST** | 19 | Mise en veille du capteur, active au niveau bas |
| Bleu | GPIO1 | **non branché** | — | Sortie d'interruption, inutilisée. Isoler l'extrémité du fil |

## Autres bornes de l'en-tête

Les bornes R1 à R3 ne servent pas de la même façon sur les deux machines. Le programme est le même : c'est la configuration enregistrée dans chaque machine qui dit ce qui est branché.

| Borne | GPIO | hydro-node | hydro-node2 |
|:-:|:-:|---|---|
| R1 | 25 | Relais statique de la pompe de circulation | Relais statique de la pompe de circulation |
| R2 | 26 | Relais statique de la lumière 1 | **Rien de branché.** Lumière 1 déclarée « non branchée » |
| R3 | 27 | Relais statique de la lumière 2 | **Rien de branché.** Lumière 2 déclarée « non branchée » |
| R4 | 21 | — | SDA du VL53L0X |
| CS | 5 | Broche d'amorçage de l'ESP32, refusée par le programme pour les capteurs de niveau. Laisser libre | Idem |

Une lumière déclarée non branchée reste à l'arrêt : son horaire est ignoré, et la page refuse de la forcer. Le réglage se trouve dans *Éclairage*, sur la carte de chaque lumière (case « Relais branché sur R2 / R3 »). Il est enregistré dans la machine et survit aux redémarrages.

## Ce que fait le programme

Source : [`src/periph_service.cpp`](../../05_logiciel/hydro-node/src/periph_service.cpp) et [`lib/hydro_core/src/hc_tank.cpp`](../../05_logiciel/hydro-node/lib/hydro_core/src/hc_tank.cpp). Détails dans [`docs/hardware_baseline.md`](../../05_logiciel/hydro-node/docs/hardware_baseline.md), section 9.

- **Bus I²C** : `Wire` sur SDA 21 et SCL 22, à 100 kHz, partagé avec l'horloge DS3231 (adresse 0x68).
- **XSHUT sur GPIO19** : c'est la ligne par défaut de la cuve « Solution nutritive ». À chaque démarrage du capteur, le programme met GPIO19 au niveau bas pour le remettre à zéro. Il le libère ensuite en passant la broche en entrée, et c'est la résistance de rappel du module qui réveille le capteur. L'ESP32 ne force donc jamais XSHUT au niveau haut. Un module sans rappel sur XSHUT en demande un : 10 kΩ vers le VDD du capteur.
- **Adresse** : le capteur répond à 0x29 à la mise sous tension. Le programme le déplace ensuite à **0x30**, l'adresse par défaut de cette cuve.
- **Mesure** : budget de mesure de 200 ms (profil « haute précision » de ST), une lecture par seconde, médiane des 5 dernières lectures valides.
- **Fin de mesure** : lue par I²C, dans le registre `RESULT_INTERRUPT_STATUS`. C'est pourquoi le fil bleu (GPIO1) reste débranché.
- **Source de la cuve** : une cuve neuve démarre en mode manuel. Sur hydro-node2, la source VL53L0X est choisie et enregistrée (*Réservoir → Solution nutritive → Configurer → Capteur*).

## Étalonnage

Une distance ne devient un volume qu'à travers un étalonnage fait sur la cuve réelle. Sans lui, la page affiche la distance en millimètres et le dosage automatique reste bloqué.

1. *Réservoir → Solution nutritive → Étalonner*.
2. Mettre dans la cuve un volume connu. Attendre que la lecture passe au vert (« stable »), puis **Capturer** et inscrire les litres.
3. Changer le niveau d'au moins 10 mm et 0,1 L, puis capturer le second repère de la même façon.
4. **Enregistrer**. Pour une cuve droite, deux repères suffisent. Une cuve irrégulière demande une table de 3 à 8 repères.

Hors des repères, le volume est affiché comme extrapolé et n'est jamais utilisé pour doser. Un étalonnage fait avant le micrologiciel `044fbffc` est à refaire : la lecture s'est déplacée d'environ 2 mm en passant au budget de 200 ms.

## Précautions

- Alimenter le module en **3,3 V** seulement. Ses résistances de rappel I²C tirent SDA et SCL vers son VCC, et le bus ne doit jamais voir 5 V.
- Le capteur n'est pas étanche. La mousse, la condensation et les éclaboussures faussent la mesure. Valider sur la vraie surface du liquide avant de faire confiance à l'étalonnage.

## Vérification

- Au démarrage, la console série affiche par exemple `level: solution VL53L0X at 0x30 (answered at 0x29), XSHUT GPIO19, budget 200 ms`. « answered at 0x29 » après un redémarrage logiciel prouve que XSHUT remet bien le capteur à zéro. Sans XSHUT branché, il répondrait déjà à 0x30.
- La commande `i2c-scan` (lecture seule) liste les appareils présents sur le bus : le VL53L0X y apparaît à 0x29 tant que le programme ne l'a pas pris en charge, et à 0x30 ensuite. Si rien ne répond, vérifier dans l'ordre : le 3,3 V et la masse du module, SDA sur R4 (GPIO21), SCL sur DC (GPIO22), puis la présence des résistances de rappel du module.
- Relevé du 2026-12-16 sur hydro-node2, capteur à environ 30 cm du liquide, 60 lectures : écart-type de 0,9 mm, 302 à 306 mm, lecture « stable » 100 % du temps. Avec l'ancien budget de 33 ms : 2,8 mm, 295 à 308 mm, stable 70 % du temps.
