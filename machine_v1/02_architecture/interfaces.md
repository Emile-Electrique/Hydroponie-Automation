# Interfaces du système

Ce document décrit **tout ce qui se branche sur quoi** : connecteurs de la carte de contrôle, broches de l'ESP32, prises 120 V, protocole réseau et interface optionnelle avec la lampe horticole. C'est la référence pour câbler, dépanner ou écrire le micrologiciel.

> ⚠️ Ce tableau reflète la **carte de contrôle rév. A** (schéma KiCad). Certaines affectations doivent encore être confirmées sur la machine réelle : voir PO-02 à PO-06 et PO-15 dans les [points ouverts](../../00_gestion_projet/points_ouverts.md).

## 1. Connecteurs de la carte de contrôle

<p align="center">
  <img src="../03_electrique/carte_de_controle/images/designation_des_pins.png" alt="Désignation des broches de la carte de contrôle" width="70%">
</p>

| Repère | Type | Broches | Fonction |
|---|---|---|---|
| **J9** | Bornier Phoenix enfichable, 4 points (1706756) | GND, GND, +12 V, +12 V | Entrée d'alimentation 12 V c.c. |
| **J1** | Bornier Phoenix enfichable, 10 points (1713888) | P1+, P1−, P2+, P2−, P3+, P3−, P4+, P4−, F1+, F1− | Sorties 12 V vers les pompes doseuses et le ventilateur |
| **J8** | Bornier Phoenix enfichable, 24 points sur 2 rangées (1708136) | Voir le détail ci-dessous | Capteurs, commandes des relais statiques, écran TFT |
| **J2** | Barrette 1 × 4, à souder | 3V3, RX0, TX0, GND | Port série (console, programmation de secours) |
| **J3** | Barrette 1 × 4, à souder | 3V3, V+, V−, GND | Fonction à documenter (PO-14) |

**Sorties J1, à commutation côté bas** : la borne « + » de chaque sortie est reliée **en permanence** au +12 V. Le MOSFET commute la borne « − » vers la masse. Pour intervenir sur une pompe, il faut donc couper l'alimentation, et pas seulement la sortie.

### Détail de J8 (groupes fonctionnels)

| Groupe | Broches | Usage |
|---|---|---|
| Entrée analogique A1 | GND, GPIO 34, 3V3 | Transmetteur de pH 4–20 mA (shunt R11 = 150 Ω sur la carte) |
| Entrée analogique A2 | GND, GPIO 32, 3V3 | Capteur à confirmer (PO-05) ; shunt R14 = 150 Ω au schéma (PO-06) |
| Entrée analogique A3 | GND, GPIO 33, 3V3 | Capteur à confirmer (PO-05) |
| Relais R1 à R3 | GPIO 25, 26, 27, chacun avec une masse | Entrées de commande (3–32 V c.c.) des relais statiques |
| Relais R4 | GPIO 21, GND | Réserve (PO-15) |
| Écran TFT (SPI) | 3V3, GND, CS (GPIO 5), RST (GPIO 19), DC (GPIO 22), SDA (GPIO 23), SCK (GPIO 18), LED | Écran de façade |

L'ordre physique exact des 24 broches est donné par la figure ci-dessus et par la sérigraphie de la carte.

## 2. Entrées et sorties de l'ESP32

| GPIO | Signal | Connecteur | Fonction | Remarques |
|:-:|---|---|---|---|
| 17 | G1 | J1 : P1 | Pompe doseuse P1 | MOSFET Q1 (PO-02) |
| 16 | G2 | J1 : P2 | Pompe doseuse P2 | MOSFET Q2 |
| 15 | G3 | J1 : P3 | Pompe doseuse P3 | MOSFET Q3 ; broche d'amorçage de l'ESP32 |
| 2 | G4 | J1 : P4 | Pompe doseuse P4 | MOSFET Q4 ; broche d'amorçage de l'ESP32 |
| 4 | G5 | J1 : F1 | Ventilateur F1 | MOSFET Q5 |
| 25 | R1 | J8 | Relais statique SSR1 | Affectation à la charge : PO-04 |
| 26 | R2 | J8 | Relais statique SSR2 | |
| 27 | R3 | J8 | Relais statique SSR3 | |
| 21 | R4 | J8 | Réserve | PO-15 |
| 34 | A1 | J8 | Mesure du pH (4–20 mA) | Entrée seulement ; ADC1 canal 6 |
| 32 | A2 | J8 | Entrée analogique 2 | ADC1 canal 4 |
| 33 | A3 | J8 | Entrée analogique 3 | ADC1 canal 5 |
| 5 | CS | J8 | Écran : sélection de puce | Broche d'amorçage |
| 18 | SCK | J8 | Écran : horloge SPI | |
| 23 | SDA | J8 | Écran : données SPI (MOSI) | |
| 22 | DC | J8 | Écran : donnée ou commande | |
| 19 | RST | J8 | Écran : réinitialisation | |
| 1 / 3 | TX0 / RX0 | J2 | Port série UART0 | Console USB du module |

**Bonnes pratiques retenues :**
- Toutes les entrées analogiques sont sur l'**ADC1**. L'ADC2 de l'ESP32 est inutilisable quand le Wi-Fi est actif.
- Les grilles des MOSFET ont une résistance série de 100 Ω et un rappel à la masse de 10 kΩ : la sortie reste à l'arrêt tant que l'ESP32 ne la commande pas, y compris pendant le démarrage. Ce rappel bas convient aussi aux broches d'amorçage GPIO 2 et 15.

### Conversion du signal de pH (A1)

Le transmetteur fournit un courant de 4 à 20 mA proportionnel au pH sur sa plage configurée (ici 0 à 14 pH) :

$$\text{pH} = 14 \times \frac{I - 4\ \text{mA}}{16\ \text{mA}} \qquad V_{A1} = I \times 150\ \Omega$$

| Courant | Tension sur A1 | pH |
|:-:|:-:|:-:|
| 4,00 mA | 0,60 V | 0,00 |
| 10,86 mA | 1,63 V | 6,00 |
| 11,64 mA | 1,75 V | 6,69 *(lecture réelle du 2026-06-21)* |
| 20,00 mA | 3,00 V | 14,00 |

Sensibilité : 1,143 mA/pH × 150 Ω ≈ **171 mV/pH**. Avec un ADC de 12 bits (≈ 0,8 mV par pas), la résolution théorique est d'environ 0,005 pH. En pratique, le bruit de l'ADC de l'ESP32 impose de moyenner plusieurs lectures. Un courant inférieur à environ 3,8 mA signale une boucle ouverte ou un transmetteur en défaut.

## 3. Prises et sorties 120 V c.a.

| Sortie | Connecteur sur le boîtier | Commandée par | Charge prévue | Limite |
|---|---|---|---|---|
| Circulation | Prise de courant (NEMA 5-15R) | Relais statique *(SSR1 ou SSR3, PO-04)* | Pompe submersible du réservoir | Selon la prise et le relais (25 A) |
| Éclairage voie 1 | Sortie C7 | Relais statique | Éclairage horticole | Courant nominal du connecteur C7 (PO-13) |
| Éclairage voie 2 | Sortie C7 | Relais statique | Éclairage horticole | Idem |
| Transmetteur de pH | Câblage interne | Toujours sous tension | QiWei PH-110 | ≤ 3 W |
| Entrée | Embase C14 | | Cordon d'alimentation | Fusible à définir (PO-12) |

## 4. Protocole réseau ESP32 ↔ serveur

L'ESP32 et l'ordinateur de supervision échangent des **commandes courtes et lisibles par une machine**, plutôt que de passer par une interface web hébergée sur l'ESP32. Le même protocole peut ainsi servir au serveur Python, à un outil de diagnostic ou à un futur service d'automatisation.

**Fonctions prévues :**

| Catégorie | Fonctions |
|---|---|
| Mesures | Demander les mesures (valeurs brutes de l'ADC, tension, courant de boucle, valeur convertie) |
| Dosage | Activer une pompe pendant une durée donnée ; arrêter une pompe ; lire et remettre à zéro le temps cumulé d'une pompe |
| Sorties | Commander la circulation, chaque voie d'éclairage, le ventilateur |
| Sécurité | Arrêt général immédiat de toutes les sorties |
| Diagnostic | État de toutes les sorties, temps de fonctionnement de l'ESP32, version du micrologiciel, qualité du signal Wi-Fi |

**Télémétrie** : l'ESP32 renvoie un message structuré qui contient les mesures, l'état des sorties, les temps cumulés et un horodatage.

> La syntaxe exacte (transport, format des messages, codes d'erreur) sera documentée ici dès que le code du micrologiciel sera versionné (PO-01). Pour chaque commande, indiquer : nom, paramètres et limites, réponse attendue, erreurs possibles, exemple.

## 5. Interface avec la lampe horticole (optionnelle)

La lampe horticole à spectre dynamique est un **projet distinct** ([dépôt de la lampe](https://github.com/Emile-Electrique/Dynamic-Spectrum-Horticulture-Lamp)). La machine hydroponique peut l'utiliser comme **un instrument parmi d'autres**, mais elle n'en dépend jamais (voir [DEC-006](../../00_gestion_projet/registre_decisions.md#dec-006--la-machine-est-indépendante-du-projet-de-lampe)).

### Deux niveaux d'intégration

| Niveau | Principe | Ce que la machine fait | Ce que la lampe fait |
|---|---|---|---|
| **1. Charge simple** | La lampe est branchée sur une sortie d'éclairage, comme n'importe quel luminaire. | Met la lampe sous tension ou hors tension selon l'horaire. | Applique sa propre recette lumineuse de façon autonome. |
| **2. Coordination logicielle** | Le serveur de supervision dialogue avec la lampe par le réseau. | Enregistre l'état de la lampe (intensité, spectre, recette en cours) **à côté** des données de la solution, et peut lui transmettre un horaire ou une recette. | Expose son interface réseau, définie et documentée dans son propre dépôt. |

### Règles de l'interface

1. **Aucune dépendance** : sans lampe, ou si la lampe ne répond pas, la machine continue de fonctionner normalement avec l'éclairage par défaut.
2. **Alimentation séparée** : la lampe garde sa propre alimentation. Elle n'est jamais alimentée par le 12 V de la machine.
3. **Puissance** : vérifier que le courant de la lampe respecte la limite de la sortie d'éclairage utilisée (PO-13).
4. **Données** : en mode coordonné, les données lumineuses sont horodatées avec la même horloge que les mesures de la solution. C'est ce qui permet de comparer des stratégies d'éclairage et de nutrition sur un même cycle de culture.
5. **Version** : la version de l'interface réseau de la lampe utilisée par le serveur est notée dans le code du serveur et dans ce document.

## 6. Interfaces hydrauliques

| Interface | Description | Détail |
|---|---|---|
| Pompes doseuses → réservoir | Tubes souples de la sortie de chaque pompe jusqu'au point d'injection | [hydraulique](../04_mecanique/hydraulique/README.md) |
| Bidons → pompes doseuses | Tubes d'aspiration plongés dans les bidons de nutriments et de correcteurs | |
| Sondes → réservoir | Position des sondes de pH, de CE, d'OD et de température, **à l'écart du point d'injection** | |
| Pompe submersible → circuit de culture | Tuyau d'alimentation et retour par gravité | |

### Affectation conseillée des pompes doseuses

| Pompe | Fluide | Remarque |
|---|---|---|
| P1 | Nutriment A (croissance) | Ne jamais doser en même temps que B sous forme concentrée |
| P2 | Nutriment B (croissance) | Idem |
| P3 | pH− (acide) | Interverrouillage logiciel avec P4 |
| P4 | pH+ (base) ou nutriment supplémentaire | Interverrouillage logiciel avec P3 |

Cette affectation reste **configurable** dans le logiciel. L'affectation réelle de chaque machine est notée dans son [dossier de machine](../../08_production/dossiers_machines/README.md).
