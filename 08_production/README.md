# 08 · Production : de la commande client à l'expédition

Cette section transforme le dépôt en **dossier de fabrication**. Quand un client commande une machine, on suit les étapes ci-dessous, dans l'ordre, et chaque étape laisse une trace dans le dossier de la machine.

> Ce processus s'applique à la **V2**, la version destinée à la vente. La V1 n'est pas vendable. Les fiches ont été rédigées d'après la V1 : elles seront à adapter quand la V2 sera assemblée.

```mermaid
flowchart LR
    A["1. Commande client<br/>fiche + acompte"] --> B["2. Approvisionnement<br/>achats + réception"]
    B --> C["3. Assemblage<br/>carte, boîtier, câblage"]
    C --> D["4. Essai final<br/>sécurité + fonctions"]
    D -->|"réussi"| E["5. Expédition<br/>emballage + documents"]
    D -->|"échoué"| C
    E --> F["Mise en service<br/>et suivi client"]
```

| Étape | Document | Sortie attendue |
|---|---|---|
| 1 | [Fiche de commande client](01_commande_client.md) | Configuration figée, numéro de série attribué, acompte reçu |
| 2 | [Approvisionnement](02_approvisionnement.md) | Toutes les pièces reçues, contrôlées et réservées pour la machine |
| 3 | [Assemblage](03_assemblage.md) | Machine assemblée, nomenclature telle que construite remplie |
| 4 | [Essai final](04_essai_final.md) | Fiche d'essai signée, tous les points conformes |
| 5 | [Expédition](05_expedition.md) | Colis expédié, numéro de suivi, facture finale |

## Les autres documents

| Document | Contenu |
|---|---|
| [`fournisseurs.csv`](fournisseurs.csv) | Fournisseurs habituels, délais, remarques (communs à toutes les versions) |
| [`dossiers_machines/`](dossiers_machines/README.md) | **Un dossier par machine produite** (numéro de série) : commande, nomenclature telle que construite, essais, expédition |
| [`revisions/`](revisions/README.md) | Révisions figées de la machine : ce qui définit exactement une « v1.0 » |
| [`documentation_client/`](documentation_client/README.md) | Ce qui est remis au client : manuel d'utilisation, guide de mise en service, consignes de sécurité, garantie |

## Prérequis avant la première vente
Ces conditions viennent de la phase 5 de la [feuille de route](../00_gestion_projet/feuille_de_route.md) et du [registre des risques](../00_gestion_projet/registre_risques.md) :
- [ ] Certification électrique obtenue, ou démarche d'approbation engagée et acceptée par le client (R-03).
- [ ] Révision de la machine figée et étiquetée ([revisions](revisions/README.md)).
- [ ] Nomenclature complète, sans ligne « À confirmer » ni « À choisir » pour les pièces de la révision vendue.
- [ ] Coût de revient et prix de vente établis ([finances](../09_finances/cout_de_revient.md)).
- [ ] Manuel d'utilisation et consignes de sécurité rédigés.
- [ ] Conditions de garantie et de vente rédigées.
- [ ] Une machine assemblée **uniquement** à partir de cette documentation, par quelqu'un qui n'a pas construit le prototype.

## Numérotation
- **Numéro de série** : `SH-AAAA-nnn` (ex. `SH-2027-001`), attribué à la commande, jamais réutilisé.
- **Facture** : `F-AAAA-nnn`, suivie dans [ventes.csv](../09_finances/ventes.csv).
- Toutes les dépenses liées à une machine portent son numéro de série dans la colonne *Destination* du [registre des dépenses](../09_finances/registre_depenses.csv).
