# 09 · Finances et comptabilité

Toutes les informations financières du projet sont ici : ce qu'on prévoit de dépenser, ce qu'on a dépensé, qui a payé quoi, le temps investi, le coût d'une machine et, plus tard, les ventes. L'objectif est double : **la transparence entre collaborateurs** et **un prix de vente juste et défendable**.

> ⚠️ **Le dépôt est public : tout ce qui est ici est visible par tout le monde**, et le reste dans l'historique Git même après suppression. Avant d'ajouter un reçu, masquer les numéros de carte et de compte, les adresses personnelles et toute autre donnée sensible.

**Règles de l'entente** ([texte complet](../00_gestion_projet/equipe_et_roles.md#entente-entre-collaborateurs)) : les contributions financières sont documentées ici et remboursées lorsque le système sera profitable. Les heures ne comptent pas comme un apport d'ici là.

## Fichiers

| Fichier | Rôle | Mis à jour |
|---|---|---|
| [`budget.csv`](budget.csv) | Budget prévu par phase et par catégorie | En début de phase |
| [`registre_depenses.csv`](registre_depenses.csv) | **Journal de toutes les dépenses**, une ligne par facture | À chaque achat |
| [`apports_membres.csv`](apports_membres.csv) | Argent ou matériel apporté par chaque membre, et remboursements | À chaque apport ou remboursement |
| [`feuille_de_temps.csv`](feuille_de_temps.csv) | Heures par membre et par domaine. **À titre informatif** : elles ne comptent pas comme un apport pour l'instant, mais servent à estimer la main-d'œuvre d'une machine | Facultatif |
| [`ventes.csv`](ventes.csv) | Factures aux clients, acomptes et paiements | À chaque vente |
| [`cout_de_revient.md`](cout_de_revient.md) | Méthode de calcul du coût d'une machine et du prix de vente | À chaque révision de la nomenclature |
| [`recus/`](recus/README.md) | Pièces justificatives numérisées | À chaque achat |

## Enregistrer une dépense en 3 étapes

1. **Numériser le reçu** et l'enregistrer dans `recus/AAAA/` sous le nom `AAAA-MM-JJ_fournisseur_total.pdf` (ex. `2026-04-02_jlcpcb_84-37.pdf`).
2. **Ajouter une ligne** dans `registre_depenses.csv` avec le numéro suivant (`D-0001`, `D-0002`…).
3. **Si vous avez payé de votre poche**, ajouter aussi une ligne dans `apports_membres.csv` (type « Avance de dépense ») en indiquant le numéro de la dépense.

Exemple de ligne (montants fictifs, à titre d'illustration seulement) :

| No | Date | Fournisseur | Description | Catégorie | Réf. nomenclature | Phase | Destination | Montant HT | TPS | TVQ | Livraison et frais | Total | Payé par | Pièce justificative |
|---|---|---|---|---|---|---|---|--:|--:|--:|--:|--:|---|---|
| D-0001 | 2026-04-02 | JLCPCB | 5 cartes de contrôle rév. A assemblées | Électronique | ELE-001 | V1 - Phase 1 | V1 | 60.00 | 3.00 | 5.99 | 15.38 | 84.37 | Membre A | recus/2026/2026-04-02_jlcpcb_84-37.pdf |

## Catégories de dépenses

Les mêmes que la nomenclature, pour pouvoir comparer le prévu et le réel :
**Électronique, Capteurs, Actionneurs, Câblage, Mécanique, Quincaillerie, Hydraulique, Consommables**, plus trois catégories propres aux finances :
- **Outillage** : outils et équipements réutilisables (fer à souder, imprimante 3D, instruments). Ce ne sont pas des coûts de la machine : on les amortit.
- **Services** : logiciels, hébergement, frais d'expédition vers un client, certification.
- **Prototypage** : pièces achetées pour essayer, casser ou comparer, qui ne finissent pas dans une machine.

## Colonne « Destination »

Elle indique **à quoi sert** la dépense. C'est elle qui permet de distinguer la recherche et développement du coût réel d'une machine vendue :
- `V1`, `V2` : développement de chaque version de la machine.
- `SH-2027-001`… : pièces d'une machine de série précise (numéro de série).
- `Stock` : pièces achetées d'avance, pas encore attribuées.
- `Général` : outillage, services, frais communs.

## Taxes (Québec)

- La **TPS** (5 %) et la **TVQ** (9,975 %) sont notées séparément. Si l'équipe s'inscrit un jour aux taxes, ces montants pourront être récupérés en crédits de taxe sur les intrants.
- Les achats à l'étranger peuvent entraîner des droits de douane et des frais de courtage : les noter dans la colonne *Livraison et frais*.
- Les achats en devises étrangères : noter la devise et le montant d'origine, et le **montant réellement débité en CAD** (relevé de carte).
- Avant la première vente, vérifier les obligations d'inscription à la TPS/TVQ (seuil du « petit fournisseur ») et la structure juridique la plus adaptée. **À valider avec un comptable.**

## Clôture mensuelle (15 minutes)

1. Vérifier que chaque reçu du mois a sa ligne dans le registre, et inversement.
2. Comparer le total dépensé au budget de la phase.
3. Faire le point sur les avances à rembourser (`apports_membres.csv`).
4. Noter les faits marquants dans le compte rendu de l'équipe ([journal](../10_journal/)).
