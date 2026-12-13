# Serveur de supervision et interface web

Application qui tourne en continu sur l'ordinateur du local de culture. Elle dialogue avec l'ESP32, enregistre les données et sert l'interface web.

## Structure proposée

```
serveur_supervision/
├── requirements.txt        dépendances Python
├── config.exemple.toml     adresse de l'ESP32, port web, limites ; copier en config.toml (ignoré par Git)
├── serveur/                communication avec les nœuds, base de données, horaires, régulation
├── web/                    pages, scripts et styles de l'interface
└── tests/
```

## Installer et lancer

```bash
python -m venv .venv
# Windows : .venv\Scripts\activate    ·    Linux/macOS : source .venv/bin/activate
pip install -r requirements.txt
python -m serveur
```

L'interface est ensuite accessible depuis un navigateur du réseau local (adresse et port à documenter ici).

## Pages de l'interface
- **Tableau de bord** : pH, CE, OD, température, valeurs brutes, état des sorties, temps de fonctionnement.
- **Dosage** : commande manuelle des pompes, temps cumulés, remise à zéro.
- **Nutrition** : consignes et tolérances de pH et de CE, réglages de régulation.
- **Circulation et éclairage** : commandes manuelles et horaires.
- **Historique** : graphiques et export CSV.
- **Configuration et diagnostic** : étalonnages, affectation des pompes, journal des événements.

Ajouter les captures d'écran de l'interface dans un sous-dossier `captures/` et les référencer ici.
