# 2026-12-13 : choix du capteur intégré

**Auteur(s)** : Emile-Electrique · **Domaines** : instrumentation, gestion

## Le problème
Le projet a atteint la phase 2 de la feuille de route, l'instrumentation. C'est là qu'on a réalisé que les mesures n'étaient pas fiables : **le capteur de pH était fortement perturbé dès que le capteur de conductivité était dans l'eau.**

| Instrument | Symptôme | Mesures à l'appui | Cause probable | Remplacé par |
|---|---|---|---|---|
| Transmetteur de pH QiWei PH-110 | Lecture fortement perturbée quand la sonde de conductivité est immergée | *À ajouter si des relevés existent* | Interaction électrique entre deux appareils séparés dans la même solution *(hypothèse)* | Capteur PHEC 5-en-1 |
| Module de conductivité analogique | Source de la perturbation | | | Capteur PHEC 5-en-1 |

## Les choix

| Fonction | Choix | Référence |
|---|---|---|
| pH, conductivité, température | Capteur **PHEC 5-en-1**, un seul transmetteur pour toutes les mesures ([DEC-011](../00_gestion_projet/registre_decisions.md)) | [Manuel](../06_BOM/fiches_techniques/capteur_5_en_1/PHEC_5-en-1_manuel_V1.1.pdf) |
| Liaison avec l'ESP32 | Module **RS485** Hutomwua | [Amazon](https://www.amazon.ca/dp/B0CTR3VWSX) |
| Dosage | Pompes péristaltiques **INTLLAB** 12 V | [Amazon](https://www.amazon.ca/dp/B07Q1C3PW2) |
| Tubes de dosage | | [Amazon](https://www.amazon.ca/dp/B0H6G4DDML) |

La structure a aussi évolué : voir les modèles [v4 et v5](../04_mecanique/README.md).

## Autres décisions du jour
- Un seul projet actif, le premier prototype est archivé (DEC-013).
- Principes de l'[entente entre collaborateurs](../00_gestion_projet/equipe_et_roles.md#entente-entre-collaborateurs) (DEC-009).
- Projet open source et public (DEC-010), sous licence MIT (DEC-012).

## Prochaines étapes
- [x] Lire la constante K sur l'électrode de conductivité : 1,0.
- [x] Vérifier que le module RS485 fonctionne en 3,3 V.
- [ ] Refaire le test qui échouait : mesurer le pH avec, puis sans, la sonde de conductivité dans l'eau ([TEST-16](../07_tests/README.md)).
