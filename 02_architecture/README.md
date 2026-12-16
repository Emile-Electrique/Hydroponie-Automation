# 02 · Architecture du système

Ce document décrit l'architecture matérielle et logicielle de la machine, la loi de commande et les mécanismes de sûreté. Il suppose des notions de base en électronique, en programmation embarquée et en asservissement. Il a été rédigé à partir du [code source](../05_logiciel/hydro-node/). En cas d'écart, le code fait foi.

Pour l'exploitation de la machine, voir le **[Manuel d'utilisation](manuel_utilisation.md)**. Pour le brochage et la compilation, voir la [section logicielle](../05_logiciel/README.md).

| Section | Sujet |
|:-:|---|
| [1](#1-problème-de-commande) | Problème de commande |
| [2](#2-architecture-matérielle) | Architecture matérielle |
| [3](#3-architecture-logicielle) | Architecture logicielle et ordonnancement |
| [4](#4-chaîne-de-mesure) | Chaîne de mesure |
| [5](#5-loi-de-commande) | Loi de commande |
| [6](#6-exécution-dune-dose) | Exécution d'une dose |
| [7](#7-machine-à-états-et-traitement-des-défauts) | Machine à états et traitement des défauts |
| [8](#8-persistance-et-reprise) | Persistance et reprise |
| [9](#9-interface-réseau) | Interface réseau |
| [10](#10-vérification) | Vérification |
| [11](#11-limites-connues) | Limites connues |

---

## 1. Problème de commande

La solution nutritive d'une culture hydroponique est un procédé lent, dont deux grandeurs doivent être régulées :

| Grandeur | Signification | Actionneurs |
|---|---|---|
| **pH** | Conditionne la disponibilité des nutriments pour la plante | Dosage d'acide (pH−) ou de base (pH+) |
| **Conductivité électrique** (EC, en mS/cm) | Image de la concentration totale en ions dissous | Dosage de deux solutions mères, A et B |

Quatre propriétés du procédé orientent la conception :

1. **Actionnement unidirectionnel.** On ajoute un réactif, on ne le retire pas. Une EC trop élevée ne se corrige que par dilution, et aucun actionneur ne le fait. Un dépassement coûte donc beaucoup plus cher qu'une correction trop lente.
2. **Retard de transport et de mélange.** La mesure n'est représentative qu'après homogénéisation du réservoir. Une correction décidée avant ce délai s'appuie sur une valeur périmée et mène au surdosage.
3. **Gain non linéaire et variable.** La réponse du pH à une dose suit une courbe de titrage. Elle dépend du pouvoir tampon de la solution, qui change avec sa composition. Aucun modèle du procédé n'est identifié à ce jour.
4. **Incompatibilité chimique.** À l'état concentré, des constituants de A et de B précipitent lorsqu'ils se rencontrent. Les deux solutions sont donc injectées séparément, avec un mélange intermédiaire.

La commande retenue est volontairement conservatrice : des impulsions de faible volume, bornées, espacées par un temps de mélange et conditionnées à la stabilité de la mesure.

---

## 2. Architecture matérielle

```mermaid
flowchart LR
    RES[("Réservoir")] -->|"électrodes"| PHEC["Transmetteur PHEC<br/>pH, EC, température"]
    PHEC <-->|"RS485, Modbus RTU<br/>9600 bauds, 8N1"| CONV["Convertisseur<br/>RS485 / UART 3,3 V"]
    CONV <-->|"UART2"| ESP["ESP32<br/>2 cœurs, Wi-Fi"]
    ESP -->|"GPIO 4, 2, 15, 16"| MOS["4 étages MOSFET<br/>côté bas, 12 V"]
    ESP -->|"GPIO 25, 26, 27"| SSR["1 à 3 relais statiques<br/>120 V c.a., selon la machine"]
    MOS --> PP["Pompes péristaltiques<br/>P1 à P4"]
    SSR --> CIRC["Pompe de circulation"]
    SSR --> LUM["Éclairage, 2 voies"]
    TOF["Télémètre VL53L0X<br/>(hydro-node2)"] -->|"I²C, GPIO 21, 22"| ESP
    ESP <-->|"HTTP, WebSocket"| NAV["Navigateur"]
    ESP -.->|"MQTT, facultatif"| PC["PC"]
```

Les pompes péristaltiques et la pompe de circulation referment la boucle sur le réservoir.

Les deux machines ne sont pas câblées pareil. hydro-node commande la circulation et deux voies d'éclairage (GPIO 25, 26 et 27). hydro-node2 ne commande que la circulation, et un télémètre VL53L0X y mesure la hauteur de la solution. Le micrologiciel est le même : chaque machine enregistre si un relais est branché sur chaque sortie d'éclairage (format de configuration 11). Une sortie déclarée non branchée est maintenue à l'arrêt, quel que soit son horaire.

| Sous-système | Réalisation | Justification |
|---|---|---|
| **Commande** | ESP32 autonome : acquisition, régulation, chronométrage et interface web sur la même puce | Aucune fonction de sûreté ne dépend du réseau ni d'un ordinateur |
| **Mesure** | Un transmetteur unique pour le pH, l'EC et la température, en liaison numérique | Le premier prototype employait deux appareils analogiques. La mesure du pH était fortement perturbée dès que la sonde de conductivité était immergée |
| **Dosage** | Pompes péristaltiques 12 V, MOSFET canal N côté bas (CSD17318Q2), diode de roue libre (SS14) | Le fluide ne touche que le tube. Le volume est, en première approximation, proportionnel au temps de marche |
| **Charges 120 V** | Relais statiques, commande de 3 à 32 V c.c. | Pilotage direct par une sortie 3,3 V, avec isolation du secteur |
| **Alimentation** | 12 V c.c., abaisseur synchrone LMR51430 vers 5 V, régulateur 3,3 V du module ESP32 | |

Chaque grille de MOSFET a une résistance série de 100 Ω et un rappel à la masse de 10 kΩ. Pendant l'amorçage, avant que le programme pilote les broches, ce rappel maintient la sortie bloquée. Le cas de GPIO 15 (pompe P3), que l'ESP32 tire vers le haut pendant la réinitialisation, reste à mesurer ([PO-29](../00_gestion_projet/points_ouverts.md)).

Détails : [carte de contrôle](../03_electrique/carte_de_controle/README.md) et [capteur](../05_logiciel/capteur_phec_modbus.md).

---

## 3. Architecture logicielle

### 3.1 Séparation entre logique et matériel

Le programme (Arduino-ESP32, sur FreeRTOS) est divisé en deux couches :

| Couche | Contenu | Dépendances |
|---|---|---|
| [`lib/hydro_core`](../05_logiciel/hydro-node/lib/hydro_core/src/) | Régulation, calcul des doses, registre, décodage Modbus, validation des réglages | Aucune : ni GPIO, ni horloge, ni mémoire flash. Le temps est passé en argument |
| [`src`](../05_logiciel/hydro-node/src/) | Pilotes, tâches FreeRTOS, stockage, réseau | ESP-IDF, Arduino |

Cette séparation rend la logique déterministe et testable sur un ordinateur, avec un temps simulé.

### 3.2 Tâches

| Tâche | Cœur | Priorité | Pile (octets) | Rôle |
|---|:-:|:-:|--:|---|
| `esp_timer` | système | système | — | Échéance de fin de dose |
| `phec` | 1 | 5 | 5120 | Seule propriétaire de l'UART2. Une transaction Modbus par seconde |
| `control` | 1 | 4 | 8192 | Seule propriétaire du moteur de régulation. Attend au plus 20 ms entre deux itérations |
| `periph` | 1 | 2 | 3584 | Bus I²C : horloge DS3231, capteurs de niveau |
| boucle Arduino | 1 | 1 | 8192 | Wi-Fi, console série, mises à jour |
| `async_tcp` | 0 | 3 | 8192 | Serveur HTTP et WebSocket |
| `mqtt` | 0 | 2 | 8192 | Publication vers un PC, si elle est activée |

La mesure et la commande s'exécutent sur le cœur 1, la pile réseau sur le cœur 0. Les tâches `phec` et `control` sont inscrites au chien de garde.

### 3.3 Communication entre tâches

- **Passage de messages.** Les demandes de l'interface web atteignent la tâche `control` par une file de 8 éléments. Aucun gestionnaire HTTP ne modifie directement l'état de la régulation.
- **Instantanés.** Chaque service publie son état dans [`shared_state`](../05_logiciel/hydro-node/src/shared_state.h), sous un mutex tenu brièvement. Les lecteurs travaillent sur une copie, et une lecture ne déclenche jamais d'acquisition.
- **Accès exclusif aux sorties.** En marche normale, seul [`actuator_service`](../05_logiciel/hydro-node/src/actuator_service.cpp) écrit sur les GPIO de sortie, en section critique, à travers l'arbitre [`OutputArbiter`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_outputs.h). L'arbitre n'admet qu'une dose à la fois : l'exclusion mutuelle entre les pompes est garantie par la structure du programme, et non par une convention entre modules.

---

## 4. Chaîne de mesure

### 4.1 Acquisition

Chaque seconde, la tâche `phec` lit cinq registres en une seule requête (fonction 0x03, registres 0x0000 à 0x0004). Les cinq grandeurs partagent donc le même instant de réception. Échange relevé le 2026-11-21, sur un capteur non étalonné :

```
Requête  01 03 00 00 00 05 85 C9
Réponse  01 03 0A 03 8A 01 26 00 D0 00 93 00 BF 3D 9E      (47 ms plus tard)
```

| Registre | Valeur brute | Conversion | Résultat |
|:-:|:-:|---|---|
| 0x0000 | 0x038A = 906 | ÷ 100 | pH 9,06 |
| 0x0001 | 0x0126 = 294 | µS/cm (K = 1) | 0,294 mS/cm |
| 0x0002 | 0x00D0 = 208 | ÷ 10, entier signé | 20,8 °C |
| 0x0003, 0x0004 | 147 et 191 | ppm | TDS et salinité, affichés seulement |

À 9600 bauds en 8N1, la requête (8 octets) et la réponse (15 octets) occupent la ligne environ 24 ms. Le délai de réponse maximal est de 300 ms, et le silence entre trames de 3,65 ms (3,5 caractères).

### 4.2 Validation et conditionnement

Une trame est acceptée seulement si son adresse, son code de fonction, sa longueur et son CRC-16 sont exacts. Elle traverse ensuite ces étages :

| Étage | Critère | Valeur d'origine |
|---|---|---|
| Plage | Température du milieu | 0 à 60 °C |
| Fraîcheur | Âge maximal d'une mesure | 3 s |
| Stabilisation | Attente après une connexion ou un changement de réglage | 10 s |
| Qualification | Lectures valides consécutives requises | 3 |
| Filtrage | Médiane glissante | 3 échantillons |
| Perte de liaison | Échecs consécutifs avant l'état hors ligne | 3 |

La **médiane** rejette entièrement une valeur aberrante isolée, là où une moyenne la diluerait dans le résultat. Son coût est un retard d'un échantillon.

L'EC, le TDS et la salinité restent indisponibles tant que l'opérateur n'a pas confirmé la constante de cellule *K*, qu'aucun registre ne fournit.

### 4.3 Critère de stabilité

Aucune correction n'est décidée en régime transitoire. Une fenêtre glissante de 120 s, entièrement couverte par des mesures fraîches, doit satisfaire deux conditions : une étendue (maximum − minimum) bornée, et une pente bornée, estimée par moindres carrés.

| Grandeur | Étendue maximale | Pente maximale |
|---|---|---|
| pH | 0,05 | 0,02 par minute |
| EC | 0,03 mS/cm | 0,02 mS/cm par minute |

---

## 5. Loi de commande

Le régulateur est échantillonné, à seuil, avec **zone morte, temporisation et impulsions bornées**. Il n'est pas de type PID : sans modèle du procédé et avec un actionnement unidirectionnel, une action intégrale accumulerait pendant le temps mort une correction impossible à annuler.

Deux boucles, pH et EC, partagent un même ordonnanceur de doses et s'activent séparément. Les décisions sont évaluées toutes les 30 s, l'EC en premier.

### 5.1 Boucle de pH

La consigne est un intervalle $[pH_{min},\ pH_{max}]$, fixé à $[5{,}6\ ;\ 6{,}0]$ à l'origine. À l'intérieur, la commande est nulle : le régulateur ne vise pas le centre. Une dose est émise si toutes ces conditions sont vraies, évaluées dans cet ordre :

| # | Condition | Motif affiché sinon |
|:-:|---|---|
| 1 | Circulation commandée | circulation arrêtée |
| 2 | Mesure valide, fraîche et qualifiée | mesure indisponible |
| 3 | Mesure stable ([4.3](#43-critère-de-stabilité)) | attente de stabilité |
| 4 | Temps de mélange de la dose précédente écoulé | attente après dose |
| 5 | Écart maintenu hors de l'intervalle pendant 30 s | dans la plage |
| 6 | Aucune dose de sens contraire depuis une heure | arrêt sur défaut |
| 7 | Plafonds, impulsion et contenu du flacon admissibles | limite de dose atteinte, bouteille vide |

La condition 6 détecte un **cycle limite** : si une dose d'acide est suivie d'une demande de base, le gain de boucle est probablement trop élevé. La machine se met alors en défaut au lieu d'osciller.

**Règle de réglage.** Pour éviter ce cycle limite, l'effet d'une dose doit rester inférieur à la largeur de l'intervalle : $|\Delta pH| < pH_{max} - pH_{min}$. Comme le pouvoir tampon varie, il faut viser nettement moins et le vérifier par un essai.

### 5.2 Boucle d'EC

La consigne suit une **recette** : une suite d'au plus 8 phases, chacune définie par une durée, une consigne $EC^*$ et une proportion $a:b$. La phase active est déduite de l'âge de la session, en temps calendaire. La dernière consigne est maintenue indéfiniment.

Une correction est déclenchée lorsque $EC < EC^* - 0{,}10$ mS/cm pendant 120 s. Au-dessus de $EC^* + 0{,}10$ mS/cm, la boucle le signale et n'agit pas.

Le volume total, proportionnel au volume du réservoir, est réparti entre les deux solutions :

$$V = d \cdot V_{res} \qquad V_A = \frac{a}{a+b}\,V \qquad V_B = V - V_A$$

où $d$ est la dose par litre, en mL/L. Exemple pour $V_{res}$ = 60 L, $d$ = 0,5 mL/L et $a:b$ = 150:100 : $V$ = 30 mL, $V_A$ = 18 mL et $V_B$ = 12 mL. Une erreur sur $V_{res}$ se répercute proportionnellement sur toutes les doses.

La paire est planifiée et vérifiée **en entier avant la première injection**. Si un plafond l'impose, les deux volumes sont réduits ensemble, pour conserver la proportion. Le temps de mélange de A sépare les deux injections. Une fois la paire engagée, l'atteinte de la consigne entre A et B n'annule pas B.

### 5.3 Du volume au temps de marche

Le volume est commandé en boucle ouverte, par la durée de marche :

$$t = \frac{V}{Q} \qquad t_{min} \le t \le \min(t_{max},\ 300\ \text{s})$$

- $Q$ est le débit étalonné de la pompe. Sans lui, aucune dose vers le réservoir n'est possible.
- $t_{min}$ est la plus courte impulsion reproductible, à mesurer. En dessous, la dose est **refusée** et jamais arrondie vers le haut : cet arrondi créerait un surdosage systématique.

### 5.4 Cadence

Après l'arrêt d'une pompe, la séquence est : mélange (300 s), remise à zéro des fenêtres de décision, puis stabilité (120 s) et persistance de l'écart, évaluées en parallèle.

| Boucle | Séquence | Période minimale entre corrections |
|---|---|---|
| pH | dose, 300 s, 120 s | ≈ 7 à 8 min |
| EC | A, 300 s, B, 300 s, 120 s | ≈ 12 à 13 min |

Si la stabilité n'est pas retrouvée 1200 s après la fin d'une dose, la machine passe en défaut.

---

## 6. Exécution d'une dose

```mermaid
sequenceDiagram
    participant C as control
    participant F as Flash (partition ctrl)
    participant A as actuator_service
    participant T as esp_timer
    C->>C: vérification des plafonds et de l'impulsion
    C->>F: intention (volume réservé, flacon)
    F-->>C: écriture confirmée
    C->>A: startDose(pompe, durée)
    A->>A: GPIO à 1, nouveau jeton
    A->>T: échéance = durée
    T->>A: échéance (jeton)
    A->>A: GPIO à 0
    A-->>C: durée de marche mesurée
    C->>F: résultat (volume estimé, flacon)
```

### 6.1 Journalisation préalable

L'intention est écrite en mémoire non volatile **avant** la mise en marche, selon le principe du *write-ahead logging*. Si cette écriture échoue, la pompe ne démarre pas. Au redémarrage, une intention sans résultat est classée incertaine : son volume total reste compté dans les plafonds, et elle n'est jamais rejouée. La sémantique obtenue est « au plus une fois », ce qui convient à une action irréversible.

Le registre conserve les 8 dernières actions. Une action incertaine n'en est jamais évincée : elle attend qu'un opérateur indique le volume réellement versé. À 8 actions incertaines, toute nouvelle dose est refusée ([PO-32](../00_gestion_projet/points_ouverts.md)).

### 6.2 Arrêt de la pompe

1. Une échéance `esp_timer`, armée pour la durée de la dose, coupe la sortie.
2. La tâche `control` vérifie cette échéance à chaque itération et coupe la sortie à son tour si la minuterie a échoué.
3. Aucune durée supérieure à 300 s n'est acceptée à la planification.

Chaque dose porte un **jeton**. Une échéance dont le jeton ne correspond pas à la dose en cours est ignorée : une minuterie périmée ne peut pas interrompre une dose plus récente.

### 6.3 Plafonds cumulatifs

Les volumes sont cumulés par pompe dans 25 compartiments horaires. Les plafonds glissants (1 h et 24 h) et le plafond de session sont vérifiés avant chaque dose. La durée d'une coupure de courant étant inconnue, tous les volumes antérieurs sont ramenés à la première heure du nouveau démarrage. Un plafond peut donc expirer trop tard, jamais trop tôt.

Un plafond non renseigné **bloque** le dosage automatique : il n'est pas interprété comme une absence de limite.

---

## 7. Machine à états et traitement des défauts

```mermaid
stateDiagram-v2
    state "Inactif" as I
    state "Régulation" as R
    state "Défaut" as D
    state "Revue après redémarrage" as V
    state "Session à l'arrêt" as S
    [*] --> I: démarrage sans session
    [*] --> V: démarrage avec session active
    I --> R: Départ
    R --> D: verrouillage, inversion, instabilité
    D --> R: Départ, cause disparue
    R --> I: Arrêter, ou défaut du capteur
    D --> I: Arrêter
    V --> S: Continuer
    V --> I: Terminer ou Arrêter
    S --> R: Départ
    S --> I: Arrêter
```

Dans le code, ces états sont les phases `idle`, `maintenance`, `fault_hold`, `recovery_hold` et `paused`. Si un défaut était en cours avant le redémarrage, **Continuer** ramène à l'état Défaut.

| Événement | Réaction | Retour en service |
|---|---|---|
| Capteur hors ligne, mesure périmée ou invalide | Arrêt de toutes les pompes doseuses, fin de la session, verrou conservé après un redémarrage | Acquittement, accepté seulement si le capteur est rétabli |
| pH hors de [4,8 ; 6,8] | Défaut, session conservée | Correction manuelle, puis Départ |
| Écart d'EC supérieur à 1,00 mS/cm | Défaut, session conservée | Idem |
| Circulation arrêtée pendant une dose | Arrêt de la dose, défaut | Départ |
| Inversion du sens de correction du pH | Défaut, session conservée | Réduction de la dose, puis Départ |
| Échec d'écriture du registre | Aucune nouvelle dose | Stockage rétabli, puis Départ |
| Redémarrage pendant une session | Pompes à l'arrêt, session retenue | Décision de l'opérateur |

- Un défaut suspend **toute** la session, y compris la boucle qui n'est pas en cause. Une boucle désactivée n'est pas surveillée.
- Chaque reprise commence par un temps de mélange complet.
- Les bornes de verrouillage du pH s'écartent automatiquement si l'intervalle choisi les dépasse.
- La fraîcheur de la mesure est réévaluée à chaque itération de `control`, avec sa propre horloge. Un blocage de la tâche `phec` est donc détecté.

---

## 8. Persistance et reprise

| Partition | Taille | Contenu |
|---|--:|---|
| `app0`, `app1` | 1,5 Mio chacune | Deux images du programme, pour revenir à la précédente si une mise à jour échoue |
| `ctrl` | 64 Kio | Registre des doses, plafonds, flacons, session |
| `cfg` | 32 Kio | Réglages, recettes, étalonnages |
| `nvs` | 20 Kio | Mots de passe et données du pilote Wi-Fi |

Les enregistrements sont versionnés et protégés par un CRC-32. Un réglage est validé, puis écrit, **avant** de remplacer la copie en mémoire vive : une écriture ratée laisse l'ancien en vigueur. Un stockage illisible n'est jamais effacé automatiquement, et interdit le dosage.

### 8.1 Deux références de temps

| | Horloge monotone | Horloge calendaire |
|---|---|---|
| Source | `esp_timer_get_time()` | NTP, module DS3231 ou navigateur |
| Propriétés | Croissante, repart de zéro à chaque démarrage | Peut être absente, ou corrigée par un saut |
| Usage | Durée des doses, mélange, stabilité, plafonds | Horaires d'éclairage, phases de la recette, horodatage |

Corriger l'heure ne peut ni prolonger une dose, ni raccourcir une attente.

### 8.2 Séquence de démarrage

1. Les huit sorties sont forcées à l'arrêt par un constructeur statique, avant `setup()`.
2. Lecture du registre, de la configuration, puis de l'horloge.
3. Classement des intentions sans résultat, et retenue de la session active.
4. Création des tâches `control`, puis `phec`.
5. Démarrage du Wi-Fi, du serveur web et de MQTT.

La régulation est donc opérationnelle avant le réseau, et indépendamment de lui.

---

## 9. Interface réseau

La page web est compressée et intégrée au programme. Elle ne charge aucune ressource externe.

| Mécanisme | Réalisation |
|---|---|
| État en direct | WebSocket, un document complet toutes les 2 s, 4 clients au plus. Repli sur l'interrogation HTTP |
| Commandes | `POST` en JSON, transmises à la tâche `control` |
| Idempotence | Chaque requête porte un `request_id`. Une répétition renvoie le résultat enregistré, sans nouvelle exécution |
| Concurrence | Contrôle optimiste : une commande de conduite porte la révision affichée et est refusée (409) si l'état a changé. **Arrêter** en est exempté |
| Redémarrage | Chaque requête vise un `boot_id`. Une commande émise avant un redémarrage est refusée |
| Mémoire | Une réponse volumineuse est refusée (503) si elle laisse moins de 40 Kio libres |

**Connectivité.** Sans réseau enregistré, la machine ouvre son propre point d'accès dès le démarrage. Si le réseau enregistré est injoignable, elle l'ouvre après 10 s, tout en continuant ses essais (mode AP+STA).

**Sécurité.** L'authentification de la page est désactivée à la compilation (`HYDRO_WEB_AUTH = 0`), et les échanges sont en HTTP. Le mot de passe d'origine du point d'accès est dérivé de l'adresse MAC par un algorithme public. La machine ne doit donc être reliée qu'à un réseau de confiance ([PO-30](../00_gestion_projet/points_ouverts.md)).

**Journalisation.** Les mesures peuvent être publiées en MQTT (QoS 0), sans mise en attente ni retransmission. Le collecteur côté PC n'existe pas encore.

---

## 10. Vérification

| Niveau | Portée | Résultat |
|---|---|---|
| Tests de la logique sur ordinateur | Régulation, doses, pannes, coupures, protocole, migrations | 209 cas sur 209 |
| Tests de la page dans un navigateur, sur un simulateur | Parcours de l'opérateur | 58 parcours sur 58 |
| Essais sur la machine (2026-11-21) | Liaison Modbus, Wi-Fi, page web | 122 réponses valides sur 122 |
| Essais sur hydro-node2 (2026-12-16) | Télémètre VL53L0X, sorties d'éclairage déclarées non branchées | Écart-type de 0,9 mm à 30 cm, redémarrage du capteur, sorties maintenues à l'arrêt |
| **Non vérifié** | Pompes et relais avec ce programme, exactitude du capteur, réponse réelle du procédé | À faire |

Le programme occupe environ 90 % d'une partition de 1,5 Mio, et 27 % de la mémoire vive en allocation statique.

Ces tests démontrent que le code respecte ses spécifications, pas que les paramètres conviennent au procédé. Le [plan de tests](../07_tests/README.md) couvre ce second volet.

---

## 11. Limites connues

| Limite | Conséquence | Piste |
|---|---|---|
| **Volume en boucle ouverte** | Une pompe désamorcée ou un tube percé n'est pas détecté | Capteur de débit, ou bilan par les capteurs de niveau |
| **Contrôle de la réponse inactif** | Le code sait détecter une correction sans effet ou de sens contraire, mais ses seuils ne sont pas réglés ([PO-33](../00_gestion_projet/points_ouverts.md)) | Mesurer le gain du procédé par des doses d'essai |
| **Compensation en température de l'EC non documentée** | Deux mesures à des températures différentes ne sont pas directement comparables | Essai d'une solution étalon à deux températures |
| **Instrument unique** | Une panne supprime toutes les mesures, et un étalonnage erroné passe inaperçu | Contrôle périodique avec un appareil indépendant |
| **Plage de l'EC** | Pleine échelle de 2,000 mS/cm avec K = 1, exactitude annoncée de ±0,02 mS/cm | Électrode K = 10, dix fois moins exacte en valeur absolue |
| **Circulation commandée, non mesurée** | Une pompe de circulation bloquée n'est pas détectée | Détecteur de débit |
| **Aucun historique embarqué** | Le graphique couvre au plus une heure, dans le navigateur | Collecteur MQTT sur PC |

---

## Repères dans le code

| Sujet | Fichier |
|---|---|
| Décisions de dosage | [`hc_engine.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_engine.cpp), `Engine::decide` |
| Répartition A:B et temps de marche | [`hc_dose.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_dose.cpp) |
| Registre et plafonds | [`hc_ledger.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_ledger.cpp) |
| Contenu des flacons | [`hc_inventory.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_inventory.cpp) |
| Filtrage et stabilité | [`hc_filter.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_filter.cpp) |
| Protocole du capteur | [`hc_phec.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_phec.cpp) |
| Arbitrage des sorties | [`hc_outputs.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_outputs.cpp) |
| Valeurs d'origine des réglages | [`hc_config.cpp`](../05_logiciel/hydro-node/lib/hydro_core/src/hc_config.cpp), `configDefaults` |
| Brochage | [`hardware_profile.h`](../05_logiciel/hydro-node/src/hardware_profile.h) |
| Séquence de démarrage | [`main.cpp`](../05_logiciel/hydro-node/src/main.cpp) |
| Page web | [`app.js`](../05_logiciel/hydro-node/web/app.js) |
