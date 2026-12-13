# V1 · 05 · Logiciel

Le logiciel se répartit sur deux machines, conformément à l'[architecture](../02_architecture/README.md#3-répartition-des-rôles-entre-lesp32-et-lordinateur) :

| Composant | Où il tourne | Langage (prévu) | Dossier |
|---|---|---|---|
| **Micrologiciel** | ESP32 de la carte de contrôle | C++ (Arduino / PlatformIO) | [`micrologiciel_esp32/`](micrologiciel_esp32/README.md) |
| **Serveur de supervision et interface web** | Ordinateur sur le réseau local | Python, avec une interface web | [`serveur_supervision/`](serveur_supervision/README.md) |
| **Outils** | Poste du développeur | Python, scripts | [`outils/`](outils/README.md) |
| **Expériences** | Divers | Croquis de test, prototypes jetables | [`experiences/`](experiences/) |

> ⚠️ **Le code actuel n'est pas encore dans le dépôt** (PO-01). C'est la tâche la plus utile qu'il reste à faire sur la V1 : tant que le code n'est pas versionné, il ne peut être ni relu, ni partagé, ni récupéré en cas de panne.

## Fonctions du micrologiciel
- Acquisition des signaux de pH, de CE, d'OD et de température : valeurs brutes de l'ADC, tension, courant de boucle et valeurs converties.
- Filtrage et moyennage des mesures ; détection des signaux débranchés ou aberrants.
- Dosage chronométré **non bloquant** sur 4 pompes, avec durée maximale par dose.
- Cumul du temps de marche de chaque pompe, avec remise à zéro individuelle.
- Commande de la circulation, des 2 voies d'éclairage et du ventilateur.
- Réception et validation des commandes, envoi de la télémétrie ([protocole](../02_architecture/interfaces.md#4-protocole-réseau-esp32--serveur)).
- État sûr au démarrage et en cas de perte de liaison ; arrêt général.
- Affichage local sur l'écran TFT ; mesure du temps de fonctionnement.

## Fonctions du serveur de supervision
- Communication avec un ou plusieurs nœuds ESP32 ; validation de la télémétrie.
- Base de données horodatée : mesures, doses, commandes, alarmes, changements d'étalonnage.
- Interface web : mesures en direct, commande des pompes, réglages de la nutrition, circulation et éclairage, configuration, graphiques historiques, export des données, diagnostic.
- Horaires quotidiens et logique de régulation (introduite par étapes).
- Coordination optionnelle avec la lampe horticole ([interface](../02_architecture/interfaces.md#5-interface-avec-la-lampe-horticole-optionnelle)).
- À terme : caméras, capteurs d'ambiance, notifications.

## Données enregistrées

| Donnée | Pourquoi |
|---|---|
| pH, CE, OD et température, horodatés, valeurs brutes et converties | Suivre la solution et diagnostiquer les capteurs |
| Doses : pompe, durée demandée, origine (manuelle ou automatique) | Traçabilité, estimation de la consommation de nutriments |
| Temps cumulés des pompes | Maintenance (remplacement des tubes), détection d'anomalies |
| États de la circulation, de l'éclairage et du ventilateur | Corréler avec l'évolution de la solution |
| Coefficients d'étalonnage et date de leur modification | Garder un historique interprétable |
| Pertes de communication, alarmes, commandes de l'utilisateur | Diagnostic |

Les données s'exportent en CSV pour un tableur, Python ou tout autre outil d'analyse scientifique. Les jeux de données retenus pour un rapport vont dans [`07_essais/donnees/`](../07_essais/).

## Règles pour le code
- **Aucun secret dans le dépôt** : identifiants Wi-Fi et adresses dans `secrets.h` (ignoré par Git) ; un `secrets.exemple.h` sert de modèle.
- Numéro de version du micrologiciel affiché au démarrage et renvoyé dans la télémétrie.
- Chaque version livrée sur une machine porte une étiquette Git (`firmware-v0.3.0`), notée dans le dossier de la machine.
