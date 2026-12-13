# Système d'hydroponie automatisé

**Une machine qui surveille et corrige la solution nutritive d'une culture hydroponique** : elle mesure l'eau, dose les nutriments et les correcteurs de pH, commande la circulation et l'éclairage, et enregistre tout.

<p align="center">
  <img src="machine_v1/log/photos/PXL_20260621_202005503.jpg" alt="La machine V1 à côté des bouteilles de nutriments" width="45%">
  &nbsp;
  <img src="machine_v1/log/photos/PXL_20260508_174301336.jpg" alt="Intérieur de la machine V1" width="50%">
  <br><em>La machine V1, en mai et juin 2026. La V2 est en conception.</em>
</p>

> **Projet d'ingénierie open source, mené en équipe.** Ce dépôt documente la machine, rassemble ses informations techniques et financières, et servira de dossier de fabrication pour commander, assembler et expédier une machine à un client.

---

## Deux versions de la machine

| | [**Machine V2**](machine_v2/README.md) | [Machine V1](machine_v1/README.md) |
|---|---|---|
| **Rôle** | **Version principale** : le travail se fait ici | Référence, toujours modifiable |
| **État** | 🟡 En conception | ✅ Construite et documentée |
| **Où on en est** | Capteur intégré, pompes et structure choisis | Arrêtée en phase 2 : la sonde de conductivité perturbait le pH |
| **Prochaine étape** | [Tester le nouveau capteur](machine_v2/07_essais/README.md) avant de l'intégrer | Versionner son code et ses sources KiCad |

---

## Où trouver quoi

La numérotation suit le déroulement d'un projet d'ingénierie. Les sections **01 à 07** et le **log** décrivent la machine : ils existent **dans chaque version**. Les autres sont communes.

| Section | Contenu | V2 | V1 |
|---|---|:-:|:-:|
| 00 Gestion de projet | Feuille de route, équipe, entente, décisions, risques, **points ouverts** | [commun](00_gestion_projet/README.md) | |
| 01 Cahier des charges | Besoins et exigences numérotées | [V2](machine_v2/01_cahier_des_charges/README.md) | [V1](machine_v1/01_cahier_des_charges/README.md) |
| 02 Architecture | Diagramme de blocs, entrées et sorties, interfaces | [V2](machine_v2/02_architecture/README.md) | [V1](machine_v1/02_architecture/README.md) |
| 03 Électrique | Cartes, schémas, branchement | [V2](machine_v2/03_electrique/README.md) | [V1](machine_v1/03_electrique/README.md) |
| 04 Mécanique | Structure, modèles 3D, hydraulique | [V2](machine_v2/04_mecanique/README.md) | [V1](machine_v1/04_mecanique/README.md) |
| 05 Logiciel | Micrologiciel, serveur, interface web | [V2](machine_v2/05_logiciel/README.md) | [V1](machine_v1/05_logiciel/README.md) |
| 06 Nomenclature | Liste des pièces commandables | [V2](machine_v2/06_nomenclature/README.md) · [**BOM en ligne**](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit) | [V1](machine_v1/06_nomenclature/README.md) |
| 07 Essais | Plan d'essais, étalonnage, rapports | [V2](machine_v2/07_essais/README.md) | [V1](machine_v1/07_essais/README.md) |
| **Log** | Notes datées et vlogs des contributeurs | [V2](machine_v2/log/README.md) | [V1](machine_v1/log/README.md) |
| 08 Production | De la commande client à l'expédition, fournisseurs | [commun](08_production/README.md) | |
| 09 Finances | Budget, dépenses, apports, coût de revient, ventes | [commun](09_finances/README.md) | |
| 10 Journal | Entrées sur le projet en général | [commun](10_journal/README.md) | |
| 11 Références | Fiches techniques, normes, glossaire | [commun](11_references/README.md) | |

### Je veux…

- **Savoir où en est le projet** → [Feuille de route](00_gestion_projet/feuille_de_route.md) et [points ouverts](00_gestion_projet/points_ouverts.md).
- **Comprendre comment la machine fonctionne** → [Architecture de la V1](machine_v1/02_architecture/README.md), la seule version construite.
- **Voir les pièces, les prix et les stocks de la V2, ou ajouter une pièce** → [BOM interactive (Google Sheets)](https://docs.google.com/spreadsheets/d/1faSwrpaMTAWnkTXoZhytyRjiU4-SfObpUl6kST5mt7w/edit).
- **Enregistrer une dépense ou un reçu** → [Finances](09_finances/README.md#enregistrer-une-dépense-en-3-étapes).
- **Raconter ce que j'ai fait aujourd'hui** → [Log de la V2](machine_v2/log/README.md).
- **Contribuer pour la première fois** → [CONTRIBUER.md](CONTRIBUER.md) et l'[entente entre collaborateurs](00_gestion_projet/equipe_et_roles.md#entente-entre-collaborateurs).

---

## Pourquoi cette machine ?

En hydroponie, les plantes poussent dans une solution nutritive dont le pH et la concentration dérivent sans cesse. Les corriger à la main demande des mesures fréquentes et des dosages précis, difficiles à tenir pendant toute une culture. La machine vise à :

- **mesurer** en continu le pH, la conductivité, l'oxygène dissous et la température de l'eau ;
- **doser** de petites quantités répétables de nutriments et de correcteurs de pH ;
- **commander** la circulation de l'eau et l'éclairage selon des horaires ;
- **enregistrer** les mesures et les actions, pour comprendre et améliorer la culture.

L'automatisation est introduite **par étapes**, de la commande manuelle à la régulation complète. Des mesures fiables en sont la condition : c'est ce qui a motivé le passage à la V2.

---

## Gouvernance et licence

Le projet a été créé par **Emile-Electrique**, qui administre le dépôt. Il est **open source** et public pour l'instant. Il pourrait devenir une entreprise incorporée, avec un dépôt privé, si les ventes le justifient un jour ([DEC-010](00_gestion_projet/registre_decisions.md)).

Le contenu est publié sous [licence MIT](LICENSE) : chacun peut le réutiliser, à condition de conserver l'avis de droits d'auteur. Les fiches techniques des fabricants, dans `11_references/`, restent la propriété de leurs auteurs.

## Conventions

Documentation en français · noms de fichiers sans accents ni espaces · dates `AAAA-MM-JJ` · montants en dollars canadiens. Le détail est dans [CONTRIBUER.md](CONTRIBUER.md), et l'historique des versions dans [CHANGELOG.md](CHANGELOG.md).
