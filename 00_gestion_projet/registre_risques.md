# Registre des risques

Évaluation : **Probabilité** (P) et **Impact** (I) notés de 1 (faible) à 3 (élevé). **Criticité = P × I**. On traite en priorité les risques de criticité 6 et 9.

| ID | Risque | P | I | Criticité | Mesures de réduction | Responsable | État |
|---|---|:-:|:-:|:-:|---|---|---|
| R-01 | **Eau et 120 V c.a. dans le même boîtier** : choc électrique ou court-circuit en cas de fuite ou d'éclaboussure | 2 | 3 | **6** | Séparer physiquement le secteur et les fluides ; mettre la carcasse et les prises à la terre ; ajouter un fusible à l'entrée ; brancher la machine sur une prise DDFT ; vérifier la continuité de la terre au test final | | Ouvert |
| R-02 | **Surdosage** de nutriments ou de correcteur de pH (erreur logicielle, capteur défaillant, commande répétée) | 2 | 3 | **6** | Présents dans le programme : durée maximale, plafonds par dose, par heure et par jour, délai de mélange, mesures confirmées, bouton Arrêter. À vérifier sur la machine | | Ouvert |
| R-03 | **Vente sans certification électrique** : un appareil branché au secteur doit être approuvé (CSA, cUL ou équivalent, ou évaluation spéciale) pour être vendu au Canada | 3 | 3 | **9** | Se renseigner tôt sur les exigences (au Québec : Régie du bâtiment, organismes accrédités) ; concevoir la machine en visant la conformité (composants certifiés, distances d'isolement, fusible, bloc d'alimentation homologué) ; budgéter l'évaluation | | Ouvert |
| R-04 | **Instruments non fiables ou qui dérivent**, ce qui fausse la régulation | 3 | 3 | **9** | Qualifier chaque instrument sur banc avant de l'intégrer ([TEST-16](../07_tests/README.md)) ; étalonnage périodique ; conservation des valeurs brutes ; comparaison avec un appareil portatif | | **Survenu sur le premier prototype** (pH perturbé par la sonde de conductivité), ouvert pour le capteur actuel |
| R-05 | **Perte du Wi-Fi ou de la page web** pendant une dose | 2 | 1 | 2 | L'ESP32 chronomètre et arrête lui-même chaque dose (DEC-014) | | Réduit, à vérifier (TEST-09) |
| R-06 | **Pièce unique ou introuvable** (capteur PHEC, connecteurs Phoenix) | 2 | 2 | 4 | Identifier une pièce de remplacement pour chaque composant critique dans la [BOM](../06_BOM/README.md) ; garder un petit stock | | Ouvert |
| R-07 | **Fichiers KiCad absents du dépôt** : perte du travail si un ordinateur tombe en panne | 2 | 3 | **6** | Code du programme ajouté au dépôt ; ajouter aussi les sources KiCad ([PO-01](points_ouverts.md)) | | Réduit, ouvert |
| R-08 | **Démarrage intempestif d'une sortie** au démarrage ou à la réinitialisation de l'ESP32 | 2 | 2 | 4 | Résistances de rappel sur les grilles (déjà présentes), sorties forcées à l'arrêt au démarrage par le programme, test de démarrage (TEST-02, PO-29) | | Ouvert |
| R-09 | **Désaccord entre collaborateurs** sur la propriété, les coûts ou les revenus | 2 | 3 | **6** | Principes établis dans l'[entente](equipe_et_roles.md#entente-entre-collaborateurs) ; registre transparent des [apports](../09_finances/apports_membres.csv) | | Réduit, ouvert |
| R-10 | **Boîtier en bois** : inflammabilité, humidité, reproductibilité | 2 | 2 | 4 | Évaluer un boîtier plastique ou métallique certifié | | Ouvert |
| R-11 | **Dépassement de budget** | 2 | 2 | 4 | Budget par phase, suivi mensuel des dépenses ([finances](../09_finances/)) | | Ouvert |
| R-12 | **Droits dispersés au moment de l'incorporation** : chaque document appartient à son créateur, donc un désaccord peut compliquer la création de l'entreprise | 1 | 3 | 3 | La licence MIT autorise déjà la réutilisation (DEC-012) ; prévoir quand même une cession des droits à l'incorporation ; garder l'historique Git des auteurs | | Réduit, ouvert |
| R-13 | **Capteur unique** : une panne du transmetteur fait perdre le pH, la conductivité et la température d'un coup | 2 | 3 | **6** | Le programme arrête tout dosage si la mesure est absente ou invalide ; garder une électrode de pH de rechange (garantie de 3 mois seulement) et un appareil portatif | | Ouvert |

## Comment ajouter un risque
1. Prendre le prochain identifiant libre (`R-14`, …).
2. Décrire le risque sous la forme *cause → conséquence*.
3. Évaluer P et I honnêtement ; proposer au moins une mesure.
4. Revoir le registre une fois par mois ou après tout incident, et noter le changement dans le [log](../10_log/README.md).
