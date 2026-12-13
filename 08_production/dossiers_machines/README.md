# Dossiers des machines produites

Chaque machine fabriquée a **son propre dossier**, nommé d'après son numéro de série. C'est son « acte de naissance » : il permet, des années plus tard, de savoir exactement ce qu'elle contient, comment elle a été testée et à qui elle a été livrée.

## Structure d'un dossier

```
dossiers_machines/
└── SH-2027-001/
    ├── 01_commande.md                  copie remplie de ../01_commande_client.md
    ├── 02_bom_construite.csv           copie de la BOM, avec les références et numéros de série réellement montés
    ├── 03_assemblage.md                notes d'assemblage, temps passé, écarts par rapport à la procédure
    ├── 04_test_final.md                copie remplie de ../04_test_final.md
    ├── 05_expedition.md                copie remplie de ../05_expedition.md
    ├── photos/                         photos de l'intérieur avant fermeture, du colis
    └── suivi.md                        interventions après livraison : garantie, réparations, mises à jour
```

## Règles
- Le numéro de série est attribué à la commande et **n'est jamais réutilisé**, même si la commande est annulée.
- La BOM *telle que construite* fait foi : si une pièce a été remplacée par un équivalent, c'est ici qu'on le note.
- Aucune donnée personnelle du client dans ce dossier (le dépôt est public) : seulement son identifiant (`CLI-nnn`).

## Registre des machines

| Numéro de série | Révision | Client | Date d'expédition | État |
|---|---|---|---|---|
| *(prototype)* | — | Équipe | — | En développement, non vendable |
