# Feuille de route

Chaque phase se termine par un **jalon vérifiable**.

```mermaid
flowchart LR
    P0["0. Concept ✅"] --> P1["1. Prototype ✅"]
    P1 --> P2["2. Instrumentation<br/>fiable 🟡"]
    P2 --> P3["3. Automatisation<br/>🟡 code prêt"]
    P3 --> P4["4. Industrialisation"]
    P4 --> P5["5. Première vente"]
    P5 --> P6["6. Autonomie"]
```

✅ terminée · 🟡 en cours · ⚪ à faire

## Phase 0 : concept ✅
Avant mars 2026. Besoin défini, ESP32 choisi.

## Phase 1 : prototype ✅
Mars à juin 2026. Carte de contrôle rév. A, boîtier en bois, installation et première culture de laitue ([récit](../10_log/2026-06-21_premier-prototype.md)).

## Phase 2 : instrumentation fiable 🟡
Objectif : des mesures et des doses auxquelles on peut se fier.

- [x] Cause des mauvaises mesures trouvée : la sonde de conductivité perturbait le pH.
- [x] Capteur remplacé par le PHEC 5-en-1 en RS485 (DEC-011), installé et lu par le programme depuis le 2026-11-17.
- [x] Constante K de l'électrode confirmée : 1,0.
- [ ] Vérifier que l'ancien problème a disparu, puis étalonner le capteur ([TEST-16](../07_tests/README.md)).
- [ ] Vérifier quelle borne commande chaque pompe (PO-02).
- [ ] Mesurer le débit des 4 pompes ([procédure](../07_tests/procedures/etalonnage_pompes_doseuses.md)).
- [ ] Tester les relais de circulation et d'éclairage avec le programme actuel.
- **Jalon** : rapports de test du pH, de la conductivité et des 4 pompes.

## Phase 3 : automatisation 🟡
Le dosage automatique est [déjà programmé](../05_logiciel/README.md#dosage-automatique). Il reste à le mettre en service, une étape à la fois :

1. Injections manuelles dans le réservoir, avec suivi des flacons.
2. Boucle de pH seule, avec des plafonds bas.
3. Boucle de conductivité seule.
4. Les deux boucles ensemble.
- **Jalon** : un cycle de culture complet en dosage automatique.

## Phase 4 : industrialisation ⚪
- Structure reproductible, BOM complète avec prix, procédure d'assemblage chronométrée.
- Manuel d'utilisation.
- Démarche de certification électrique (risque R-03 du [registre](registre_risques.md)).
- **Jalon** : une deuxième machine assemblée **uniquement** à partir du dépôt, par quelqu'un qui n'a pas construit la première.

## Phase 5 : première vente ⚪
- Coût de revient et prix de vente établis ([finances](../09_finances/cout_de_revient.md)).
- Processus de commande et d'expédition éprouvé ([production](../08_production/README.md)).
- **Jalon** : première machine livrée et mise en service chez un client.

## Phase 6 : autonomie du projet ⚪
À envisager seulement lorsque les ventes la justifient ([DEC-010](registre_decisions.md)) : incorporation, partage des revenus selon l'[entente](equipe_et_roles.md#entente-entre-collaborateurs), passage éventuel du dépôt en privé.
