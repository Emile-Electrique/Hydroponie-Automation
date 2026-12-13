# V1 · 02 · Architecture du système

Cette section explique **comment la machine est organisée** : ses sous-systèmes, leurs rôles, et la circulation de l'énergie et de l'information entre eux. Pour le détail des broches, des connecteurs et des protocoles, voir [interfaces.md](interfaces.md).

## 1. Diagramme de blocs

<p align="center">
  <img src="diagrammes/diagramme_de_blocs.png" alt="Architecture système : contrôle hydroponique" width="85%">
</p>

Sources : [diagramme_de_blocs.pdf](diagrammes/diagramme_de_blocs.pdf). La même architecture en version texte, modifiable directement dans GitHub :

```mermaid
flowchart LR
    C14["Embase secteur C14<br/>120 V c.a."] --> PSU["Bloc d'alimentation<br/>12 V c.c. 10 A"]
    C14 --> SSR["Relais statiques<br/>SSR1 à SSR3"]
    C14 --> PHT["Transmetteur de pH<br/>QiWei PH-110"]
    PSU --> CB["Carte de contrôle<br/>ESP32"]
    CB -->|"GPIO 25 à 27"| SSR
    SSR --> PC["Pompe submersible<br/>(circulation)"]
    SSR --> L1["Éclairage voie 1"]
    SSR --> L2["Éclairage voie 2"]
    CB -->|"MOSFET 12 V"| PD["Pompes doseuses<br/>P1 à P4"]
    CB -->|"MOSFET 12 V"| F1["Ventilateur F1"]
    PHT -->|"4 à 20 mA"| CB
    CE["Capteur de<br/>conductivité"] -- "analogique" --> CB
    OD["Capteur d'oxygène<br/>dissous"] -- "analogique" --> CB
    T["Sonde de température<br/>DS18B20"] -- "1-Wire" --> CB
    CB -->|"SPI"| TFT["Écran TFT<br/>(façade)"]
    CB <-->|"Wi-Fi"| SRV["Ordinateur de supervision<br/>serveur et interface web"]
    SRV <--> NAV["Navigateur<br/>de l'utilisateur"]
```

## 2. Sous-systèmes

| Sous-système | Composants principaux | Rôle | Documentation |
|---|---|---|---|
| **Alimentation** | Embase C14, bloc 12 V 10 A, convertisseur 12 V → 5 V sur la carte | Distribuer l'énergie en sécurité | [03_electrique](../03_electrique/README.md) |
| **Commande** | Carte de contrôle maison, module ESP32 DevKitC 30 broches | Lire les capteurs, commander les sorties, communiquer | [carte de contrôle](../03_electrique/carte_de_controle/README.md) |
| **Mesure** | Transmetteur de pH 4–20 mA, capteur de CE, capteur d'OD Atlas Surveyor, sonde DS18B20 | Connaître l'état de la solution | [interfaces](interfaces.md#2-entrées-et-sorties-de-lesp32) |
| **Dosage** | 4 pompes péristaltiques Kamoer NKP 12 V | Ajouter des nutriments ou corriger le pH par petites doses | [interfaces](interfaces.md) |
| **Puissance 120 V** | 3 relais statiques SSR-25 DA, prise de courant, 2 sorties C7 | Commander la circulation et l'éclairage | [03_electrique](../03_electrique/README.md) |
| **Interface locale** | Écran TFT SPI en façade, afficheur du transmetteur de pH | Lire l'état de la machine sans ordinateur | [interfaces](interfaces.md) |
| **Supervision** | Ordinateur sur le réseau local, serveur Python, base de données, interface web | Historique, horaires, logique de haut niveau, interface utilisateur | [05_logiciel](../05_logiciel/README.md) |
| **Hydraulique** | Réservoir de 100 L, pompe submersible, tubulures, points d'injection | Faire circuler et mélanger la solution | [04_mecanique/hydraulique](../04_mecanique/hydraulique/README.md) |
| **Boîtier** | Caisson en bois, façades imprimées en 3D, rail DIN, goulottes | Protéger, organiser et ventiler l'électronique | [04_mecanique](../04_mecanique/README.md) |

## 3. Répartition des rôles entre l'ESP32 et l'ordinateur

| L'ESP32 (temps réel, proche du matériel) | L'ordinateur de supervision (haut niveau) |
|---|---|
| Acquisition et filtrage des signaux analogiques | Stockage de l'historique et export des données |
| Chronométrage local des doses (non bloquant) | Interface web et graphiques |
| Cumul du temps de marche de chaque pompe | Horaires d'éclairage et de circulation |
| Validation des commandes reçues (format, limites) | Calculs de régulation et recommandations de dosage |
| État sûr au démarrage et en cas de perte de liaison | Alarmes, journal des événements, coefficients d'étalonnage |
| Affichage local sur l'écran TFT | Coordination avec d'autres instruments (ex. la lampe) |

**Pourquoi ce découpage ?** Une dose en cours ne doit pas dépendre du réseau : l'ESP32 l'arrête lui-même au bout du temps prévu. À l'inverse, l'interface et les algorithmes évoluent souvent : on les modifie sur l'ordinateur sans reprogrammer la carte. Voir [DEC-001](../../00_gestion_projet/registre_decisions.md#dec-001--esp32-comme-nœud-de-commande-ordinateur-pour-la-supervision).

## 4. Séquence type d'une correction

Une mesure prise juste à côté du point d'injection ne représente pas le réservoir. La correction suit donc toujours une séquence de type *mesurer → doser → mélanger → revérifier* :

```mermaid
sequenceDiagram
    participant S as Serveur
    participant E as ESP32
    participant R as Réservoir
    S->>E: Circulation en marche
    E->>R: Pompe submersible ON
    Note over R: Brassage (délai de mélange)
    S->>E: Demande de mesure
    E-->>S: pH, CE, OD, T (valeurs brutes et converties)
    S->>S: Mesure confirmée sur plusieurs lectures ?
    S->>E: Dose pompe P3 (pH−) pendant 0,50 s
    E->>R: P3 ON puis OFF après 0,50 s (chronométré localement)
    E-->>S: Dose terminée, temps cumulé P3
    Note over R: Nouveau délai de mélange
    S->>E: Nouvelle mesure
```

## 5. Modes de fonctionnement

| Mode | Description | État |
|---|---|---|
| **Manuel supervisé** | L'utilisateur lit les mesures et déclenche lui-même chaque dose. Tout est enregistré. | Disponible |
| **Assisté** | Le serveur calcule une recommandation ; l'utilisateur l'approuve. | À développer |
| **Automatique limité** | Petites corrections automatiques, plafonnées par dose et par jour. | À développer |
| **Boucle fermée** | Régulation continue du pH et de la CE avec limites de sécurité. | Objectif final |

L'ordre d'introduction de ces modes est fixé dans la [feuille de route](../../00_gestion_projet/feuille_de_route.md).

## 6. Comportement en cas de défaut

| Situation | Réaction attendue |
|---|---|
| Démarrage ou réinitialisation de l'ESP32 | Toutes les sorties à l'arrêt (résistances de rappel de 10 kΩ sur les grilles des MOSFET, initialisation logicielle) |
| Perte de la liaison Wi-Fi | Fin normale de la dose en cours, aucune nouvelle dose, horaires d'éclairage et de circulation maintenus localement *(comportement à confirmer dans le micrologiciel)* |
| Commande mal formée ou hors limites | Commande rejetée et signalée |
| Mesure aberrante ou capteur débranché (ex. < 3,8 mA sur la boucle de pH) | Mesure marquée invalide, aucun dosage automatique |
| Coupure de courant | Redémarrage dans l'état sûr, puis reprise des horaires |
| Arrêt d'urgence logiciel | Toutes les sorties coupées immédiatement |

## 7. Bilan de puissance sur le 12 V

| Consommateur | Courant typique | Source |
|---|---|---|
| Pompe doseuse Kamoer NKP 12 V (×4) | 0,25 A chacune, soit 1,0 A si les 4 tournent | Fiche technique |
| Ventilateur F1 | ≈ 0,1 A *(à mesurer)* | |
| ESP32 et écran, par le convertisseur 5 V | ≈ 0,25 A sous 5 V en émission Wi-Fi, soit ≈ 0,12 A sous 12 V | Estimation, rendement d'environ 85 % |
| **Total au pire cas** | **≈ 1,3 A** | |

Le bloc d'alimentation fournit 10 A : la marge est très large. Un bloc plus petit (et moins cher) suffirait, ou bien la réserve peut servir à de futurs actionneurs 12 V. Chaque sortie MOSFET de la carte est prévue pour 2 A. Le convertisseur LMR51430 fournit jusqu'à 3 A sous 5 V.

## 8. Décisions d'architecture

Les choix structurants (ESP32 et ordinateur, transmetteur 4–20 mA, relais statiques, sorties MOSFET côté bas, automatisation progressive, indépendance vis-à-vis de la lampe) sont justifiés dans le [registre des décisions](../../00_gestion_projet/registre_decisions.md).
