# 05 · Logiciel

| | |
|---|---|
| **Code source** | [`hydro-node/`](hydro-node/) |
| **Notes techniques détaillées** (en anglais) | [`hydro-node/README.md`](hydro-node/README.md) et [`hydro-node/docs/`](hydro-node/docs/) |
| **Capteur** | [Câblage et protocole](capteur_phec_modbus.md) |
| **Architecture** | [Matériel, tâches, loi de commande, sûreté](../02_architecture/README.md) |
| **Mode d'emploi** | [Manuel d'utilisation](../02_architecture/manuel_utilisation.md) |

Cette page résume le programme **qui tourne dans la machine** : `hydro-node` 0.1.0, code du 2026-12-16. En cas d'écart, **le code a raison** et cette page est à corriger.

## En bref

- **L'ESP32 fait tout lui-même** : il lit le capteur, décide des doses, les chronomètre et sert sa propre page web.
- La machine continue de fonctionner sans Internet, sans ordinateur et sans page ouverte.
- Une seule pompe doseuse tourne à la fois, toujours pour une durée limitée.

```mermaid
flowchart LR
    PHEC["Capteur PHEC<br/>pH, conductivité, température"] -->|"RS485<br/>Modbus RTU"| CONV["Module RS485"]
    CONV -->|"UART2"| ESP["ESP32<br/>hydro-node"]
    ESP -->|"4 MOSFET, 12 V"| P["Pompes doseuses<br/>P1 à P4"]
    ESP -->|"relais"| C["Circulation"]
    ESP -->|"0 à 2 relais<br/>selon la machine"| L["Lumières 1 et 2"]
    ESP <-->|"Wi-Fi"| NAV["Page web<br/>téléphone ou ordinateur"]
    ESP -.->|"MQTT, facultatif"| PC["Journalisation<br/>sur un PC"]
    OPT["Horloge DS3231 et<br/>capteurs de niveau<br/>(VL53L0X sur hydro-node2)"] -.-> ESP
```

## Broches

Source : [`src/hardware_profile.h`](hydro-node/src/hardware_profile.h). La colonne « Borne » vient du [schéma de la carte](../03_electrique/carte_de_controle/README.md).

| Fonction dans le programme | GPIO | Borne de la carte rév. A |
|---|:-:|---|
| Pompe doseuse **P1** | 4 | J1, marquée **F1** |
| Pompe doseuse **P2** | 2 | J1, marquée **P4** |
| Pompe doseuse **P3** | 15 | J1, marquée **P3** |
| Pompe doseuse **P4** | 16 | J1, marquée **P2** |
| Sortie MOSFET libre, sans charge | 17 | J1, marquée **P1** |
| Relais de circulation | 25 | J8, R1 |
| Relais de lumière 1 | 26 | J8, R2. **Rien de branché sur hydro-node2** |
| Relais de lumière 2 | 27 | J8, R3. **Rien de branché sur hydro-node2** |
| Capteur PHEC : émission et réception | 23 et 18 | J8 |
| I²C : SDA et SCL (horloge, niveau) | 21 et 22 | J8 |
| Capteurs de niveau VL53L0X : XSHUT | 19 et 33 | J8 : 19 = RST, 33. Sur hydro-node2 : SDA sur R4, SCL sur DC, XSHUT sur RST ([branchement](../03_electrique/schemas_de_branchement/capteur_vl53l0x.md)) |
| Capteurs de niveau HC-SR04 : TRIG et ECHO | 13 et 35, 14 et 33 | 13, 14 et 35 ne sont sur aucune borne |
| Console série | 1 et 3 | J2 et USB |
| Anciennes entrées analogiques, **non lues** | 32 et 34 | J8 |

> ⚠️ **Les numéros de pompe du programme ne suivent pas ceux de la carte.** Seule P3 correspond. Brancher d'après le GPIO, puis vérifier chaque pompe une à une avant de la relier à un flacon ([PO-02](../00_gestion_projet/points_ouverts.md)).

**Capteur PHEC** : l'ordre des deux broches se règle pour chaque machine. La première utilise 23 en émission et 18 en réception, la deuxième (`hydro-node2`) fait l'inverse. La page web indique « vérifié par réponse » quand l'ordre est bon.

## Mesure

Un seul instrument donne le pH, la conductivité, la température, le TDS et la salinité ([fiche du capteur](capteur_phec_modbus.md)).

- Une lecture par seconde. Une mesure de plus de 3 s est périmée.
- Après une connexion : 10 s de stabilisation, puis 3 bonnes lectures de suite avant de servir au dosage.
- Le dosage utilise la médiane des 3 dernières lectures.
- La conductivité reste indisponible tant que la constante K de l'électrode n'est pas confirmée.
- Le TDS, la salinité et la température sont affichés seulement. Ils ne déclenchent aucune dose.

## Dosage automatique

Deux boucles **indépendantes**, qu'on choisit sur le tableau de bord avant de lancer une session :

| Boucle | Consigne | Correction |
|---|---|---|
| **Conductivité** | Recette par phases : durée en jours, cible en mS/cm, proportion A:B | Nutriment A, attente, puis nutriment B |
| **pH** | Un minimum et un maximum (5,6 à 6,0 par défaut) | Une dose de pH+ ou de pH−, seulement hors de la plage |

- **Départ** lance une nouvelle session à la phase 1. **Arrêter** coupe les pompes et termine la session. Il n'y a pas de pause.
- Durée d'une dose = volume demandé ÷ débit étalonné de la pompe.
- Le rôle de chaque pompe (nutriment A, nutriment B, pH+, pH−) se choisit dans la page web. Aucun n'est attribué d'avance.
- Quand le dosage automatique est arrêté, on peut aussi injecter un volume à la main depuis la page.

### Protections

| Protection | Comportement |
|---|---|
| Démarrage | Les 8 sorties sont mises à l'arrêt avant toute autre action du programme |
| Durée maximale | 300 s par dose, imposée par le programme, en plus des limites réglées par pompe |
| Plafonds | Par dose, par heure, par 24 h et par session |
| Dose trop courte | Refusée si elle est sous l'impulsion fiable de la pompe, jamais arrondie vers le haut |
| Mélange | Attente après chaque dose (5 min par défaut), valable pour les deux flacons de la boucle |
| Panne du capteur | Toutes les pompes s'arrêtent, la session se termine et reste bloquée jusqu'à **Acquitter** |
| Corrections sans effet | Arrêt prévu après 3 corrections inefficaces, mais **inactif** tant que l'effet attendu n'est pas réglé ([PO-33](../00_gestion_projet/points_ouverts.md)) |
| Circulation | Exigée pour doser, par défaut |
| Coupure de courant | Aucune dose n'est rejouée. Une dose interrompue est signalée comme incertaine. Une session en cours attend une décision de l'opérateur |
| Registre des doses | Chaque dose est inscrite en mémoire **avant** de démarrer la pompe |

## Éclairage et circulation

- **Lumières 1 et 2** : un horaire quotidien chacune, avec `Forcer ON`, `Schedule` et `Forcer OFF`. Un forçage dure jusqu'à ce qu'on le retire. Sans heure valide, une lumière à l'horaire reste éteinte.
- **Câblage propre à chaque machine** : la carte de chaque lumière a une case « Relais branché sur R2 / R3 ». Décochée, la sortie reste à l'arrêt, son horaire est ignoré et elle ne peut pas être forcée. hydro-node a ses deux relais. hydro-node2 n'en a aucun, et ses deux lumières sont déclarées non branchées. Le réglage est enregistré dans la machine (configuration format 11).
- **Circulation** : marche ou arrêt, choisi à la main. Il n'y a pas d'horaire.

## Page web

| Onglet | Contenu |
|---|---|
| **Tableau de bord** | pH et conductivité en direct, choix des boucles, graphique de la dernière heure |
| **Nutriments** | Les 4 flacons : quantité estimée, étalonnage des pompes, limites, injection manuelle |
| **Éclairage** | Horaires et forçages des deux lumières |
| **Réservoir** | Volume de la solution et de la réserve d'eau, circulation |
| **Capteur PHEC** | Mesures, communication, étalonnage, diagnostics |
| **Connectivité** | Wi-Fi, heure, journalisation, nom de la machine |

**Se connecter :**
1. Sans réseau enregistré, la machine crée son propre Wi-Fi, `HYDRO-XXXX` par défaut.
2. S'y connecter avec un téléphone, puis ouvrir `http://192.168.4.1/`.
3. **Changer le mot de passe du Wi-Fi de la machine** : *Connectivité → Réseau → Point d'accès*. Celui d'origine se calcule à partir de l'adresse MAC, et la méthode est dans le code public.
4. Dans *Connectivité*, choisir le réseau du local. Si ce réseau tombe, le Wi-Fi de la machine revient après 10 s.

> La page web ne demande **pas de mot de passe** : toute personne sur le même réseau peut commander les pompes. Utiliser un réseau protégé ([PO-30](../00_gestion_projet/points_ouverts.md)).

## Ce que le programme ne fait pas

- **Pas d'oxygène dissous**, ni de sonde DS18B20, d'écran TFT ou de ventilateur : le code ne les connaît pas.
- **Pas d'historique** dans la machine : le graphique garde au plus une heure, dans le navigateur.
- **Pas d'archives sur PC** pour l'instant : la machine peut publier ses mesures en MQTT, mais le programme qui les enregistrerait n'existe pas encore.

## Organisation du code

Projet PlatformIO (Arduino pour ESP32), environnement `esp32dev`.

| Dossier ou fichier | Rôle |
|---|---|
| [`lib/hydro_core/`](hydro-node/lib/hydro_core/src/) | Toute la logique, sans accès au matériel, donc testable sur un ordinateur |
| `hc_engine` | Sessions, boucles de pH et de conductivité, pannes |
| `hc_dose`, `hc_ledger`, `hc_inventory` | Calcul des doses, registre et plafonds, contenu des flacons |
| `hc_outputs` | Qui a le droit de commander chaque sortie |
| `hc_phec`, `hc_tank`, `hc_rtc` | Protocole du capteur, réservoirs, horloge |
| `hc_config` | Réglages, valeurs par défaut et validation |
| [`src/`](hydro-node/src/) | Accès au matériel et services |
| `hardware_profile` | **Les broches** |
| `actuator_service` | Seul fichier qui écrit sur les sorties |
| `control_service`, `phec_service`, `rs485_transport` | Boucle de contrôle et bus du capteur |
| `periph_service` | Bus I²C, horloge, niveaux |
| `web_service`, `mqtt_service`, `maintenance_service` | Page web, MQTT, Wi-Fi et mises à jour |
| [`web/`](hydro-node/web/) | La page web, intégrée au programme à la compilation |
| [`test/`](hydro-node/test/) | Tests automatiques |
| [`tools/`](hydro-node/tools/) | Outils, dont un simulateur de la page web (`run_mock.cmd`) |
| [`pc_integration/`](hydro-node/pc_integration/README.md) | Ce qu'il faut pour enregistrer les mesures sur un PC. Pas encore utilisé |

### Compiler et tester

Dans VS Code avec PlatformIO, ouvrir le dossier `05_logiciel/hydro-node`. En ligne de commande, depuis ce dossier :

```powershell
pio run -e esp32dev          # compiler
pio test -e host_test        # tests, sans matériel
pio run -e esp32dev_sim      # simulation : aucune sortie ne s'active
```

**Travailler à partir de ce dossier**, pour que le dépôt et la machine restent identiques.

Avant de téléverser : couper l'alimentation des pompes et sauvegarder la mémoire de la carte. Cette sauvegarde contient les mots de passe Wi-Fi : **ne jamais la mettre dans le dépôt**.

### Le dépôt et la machine ont-ils le même code ?

La page web affiche la version installée, par exemple `202611212015-6e3bb073`. Les 8 derniers caractères sont l'empreinte du code. La compilation affiche la même empreinte (`hydro-node build id`) : si elles sont identiques, le code l'est aussi. Versions connues :

| Empreinte | Où | Contenu |
|---|---|---|
| `6e3bb073` | Installée sur `hydro-node2` (2026-11-21) | Version importée à l'origine |
| `03e13018` | Jamais installée | Page web : reprise après un redémarrage, vérification des doses interrompues |
| `044fbffc` | **Installée sur `hydro-node2` (2026-12-16)**, dans ce dépôt | Le contenu de `03e13018`, plus : câblage des lumières propre à chaque machine, capteur VL53L0X qui redémarre correctement, mesure à 200 ms |

### Ce qui n'a pas été importé

- Les **sauvegardes de mémoire** et les anciens fichiers `.bin` : ils contiennent des mots de passe Wi-Fi.
- Les captures d'écran qui montrent l'identité des machines, et les consignes de travail du dossier `Reference/`.

Dans les notes et les tests, les adresses MAC, les adresses locales et le nom du réseau ont été **remplacés par des valeurs fictives**.

## État de la mise en service

Relevé dans les notes de validation du code, au 2026-12-16. À mettre à jour après chaque test sur la machine.

| Élément | État |
|---|---|
| Lecture du capteur | ✅ 122 réponses valides sur 122 |
| Constante K de l'électrode | ✅ K = 1,0, lue sur l'étiquette |
| Page web et Wi-Fi | ✅ Puissance d'émission limitée à 9,5 dBm, car l'alimentation 3,3 V faiblit probablement ([PO-27](../00_gestion_projet/points_ouverts.md)) |
| Étalonnage du pH et de la conductivité | ⚪ À faire |
| Sorties, pompes et relais | ⚪ Jamais testés avec ce programme |
| Débit des pompes | ⚪ À mesurer |
| Horloge DS3231 | 🔴 Non détectée sur le bus I²C ([PO-28](../00_gestion_projet/points_ouverts.md)) |
| Capteur de niveau VL53L0X (hydro-node2) | 🟡 Branché et lu : environ 303 mm, écart-type 0,9 mm. Étalonnage sur la cuve à faire |
| Câblage des lumières (hydro-node2) | ✅ R2 et R3 déclarés non branchés, sorties maintenues à l'arrêt |
