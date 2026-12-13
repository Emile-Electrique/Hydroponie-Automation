# Étape 1 : fiche de commande client

> Copier cette fiche dans `dossiers_machines/SH-AAAA-nnn/01_commande.md` et la remplir avec le client.
> **Le dépôt est public** : ne pas y inscrire les coordonnées personnelles du client : utiliser un identifiant (`CLI-001`) et conserver les coordonnées hors du dépôt.

## Identification

| | |
|---|---|
| Numéro de série attribué | SH-AAAA-nnn |
| Identifiant client | CLI-nnn |
| Date de la commande | AAAA-MM-JJ |
| Révision de la machine | machine-vX.Y |
| Responsable de la commande | |
| Date de livraison promise | AAAA-MM-JJ |

## Configuration

| Élément | Choix | Remarques |
|---|---|---|
| Capteur de pH (transmetteur 4–20 mA) | ☐ Inclus | De série |
| Capteur de conductivité | ☐ Inclus | De série |
| Capteur d'oxygène dissous | ☐ Inclus ☐ Non | |
| Sonde de température | ☐ Inclus | De série |
| Pompe submersible de circulation | ☐ Fournie ☐ Client | Débit requis : ___ L/h |
| Affectation des pompes doseuses | P1 : ___ P2 : ___ P3 : ___ P4 : ___ | [Affectation conseillée en V1](../machine_v1/02_architecture/interfaces.md#affectation-conseillée-des-pompes-doseuses) |
| Éclairage branché sur les sorties | Voie 1 : ___ W · Voie 2 : ___ W | Vérifier la limite des sorties |
| Option lampe à spectre dynamique | ☐ Oui ☐ Non | Projet séparé ; [interface](../machine_v1/02_architecture/interfaces.md#5-interface-avec-la-lampe-horticole-optionnelle) |
| Ordinateur de supervision | ☐ Fourni ☐ Client | Configuration requise à préciser |
| Consommables de mise en service | ☐ Inclus | Tampons pH, étalon de CE |
| Installation sur place | ☐ Oui ☐ Non | |

## Installation chez le client
- Volume du réservoir : ___ L
- Type de système de culture : ___
- Réseau Wi-Fi disponible près de la machine : ☐ Oui ☐ Non
- Prise de courant avec disjoncteur différentiel (DDFT) à proximité : ☐ Oui ☐ Non

## Conditions commerciales

| | |
|---|---|
| Prix HT | |
| Acompte demandé (___ %) | |
| Date de réception de l'acompte | |
| Mode d'expédition | ☐ Ramassage ☐ Livraison ☐ Transporteur |
| Garantie | ___ mois |

## Validation
- [ ] Configuration relue avec le client.
- [ ] Acompte reçu et noté dans [ventes.csv](../09_finances/ventes.csv).
- [ ] Dossier `dossiers_machines/SH-AAAA-nnn/` créé.
- [ ] Délai d'approvisionnement vérifié (la carte de contrôle a le délai le plus long).
