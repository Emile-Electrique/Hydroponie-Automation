# Feuille de route

La machine évolue par phases. Chaque phase se termine par un **jalon vérifiable**, et on ne passe à la suivante que lorsque les essais sont concluants.

```mermaid
flowchart LR
    subgraph V1["Machine V1 (référence)"]
        A0["Phase 0<br/>Concept ✅"] --> A1["Phase 1<br/>Prototype ✅"]
        A1 --> A2["Phase 2<br/>Instrumentation ⏹"]
    end
    A2 -->|"instruments<br/>non fiables"| B0
    subgraph V2["Machine V2 (principale)"]
        B0["Phase 0<br/>Conception 🟡"] --> B1["Phase 1<br/>Prototype"]
        B1 --> B2["Phase 2<br/>Instrumentation<br/>fiable"]
        B2 --> B3["Phase 3<br/>Automatisation"]
        B3 --> B4["Phase 4<br/>Industrialisation"]
        B4 --> B5["Phase 5<br/>Première vente"]
        B5 --> B6["Phase 6<br/>Autonomie"]
    end
```

Légende : ✅ terminée · 🟡 en cours · ⚪ à faire · ⏹ arrêtée

---

# Machine V2 (version principale)

## V2 · Phase 0 : Conception 🟡 (en cours)
- [x] Cause des mesures non fiables de la V1 identifiée : interférence entre la conductivité et le pH.
- [x] Capteur choisi : [PHEC 5-en-1 en RS485](registre_decisions.md) (DEC-011), pompes et tubes de dosage choisis.
- [ ] Vérifier la constante K de l'électrode et le module RS485 (PO-23, PO-25).
- [ ] **Qualifier le capteur sur banc** avant de l'intégrer ([ESS-16](../machine_v2/07_essais/README.md)).
- [ ] Décider de la mesure de l'oxygène dissous (PO-24).
- [ ] Décider ce qui est repris de la V1 : carte, relais, boîtier, logiciel (PO-20).
- [ ] Documenter la structure des modèles v4 et v5 (PO-21).
- [ ] Réviser le [cahier des charges](../machine_v2/01_cahier_des_charges/README.md).
- **Jalon** : instruments qualifiés, architecture et structure arrêtées.

## V2 · Phase 1 : Prototype ⚪
- Électronique, structure, câblage et logiciel de la V2 assemblés.
- Commande manuelle supervisée de toutes les sorties.
- **Jalon** : la V2 pilote une culture réelle en mode manuel.

## V2 · Phase 2 : Instrumentation fiable ⚪
Objectif : des mesures auxquelles on peut se fier avant d'automatiser quoi que ce soit. **C'est l'étape que la V1 n'a pas franchie.**
- Étalonnage des instruments dans la machine et des pompes doseuses.
- Mesure du bruit pendant la commutation des pompes et des relais.
- Journalisation continue sur au moins 7 jours, sans perte de données.
- **Jalon** : rapports d'essai démontrant les exigences de mesure du [cahier des charges](../machine_v2/01_cahier_des_charges/README.md).

## V2 · Phase 3 : Automatisation progressive ⚪
Chaque étape n'est activée qu'après validation de la précédente :
1. Mesure et dosage manuel.
2. Dosage chronométré avec suivi du temps de marche.
3. Conversion temps → volume grâce à l'étalonnage des pompes.
4. Délais de mélange automatiques après chaque dose.
5. Recommandations de dosage calculées par le serveur.
6. Dosage proposé par le système, approuvé par l'utilisateur.
7. Correction automatique limitée (petites doses, plafond journalier).
8. Régulation en boucle fermée avec limites de sécurité.
- **Jalon** : un cycle de culture complet en mode automatique, dans les tolérances du cahier des charges.

## V2 · Phase 4 : Industrialisation ⚪
- Structure reproductible, nomenclature complète avec prix, procédure d'assemblage chronométrée.
- Manuel d'utilisation et guide de mise en service.
- Démarche de certification électrique (risque R-03 du [registre](registre_risques.md)).
- **Jalon** : une deuxième machine assemblée **uniquement** à partir du dépôt, par quelqu'un qui n'a pas construit la première.

## V2 · Phase 5 : Première vente ⚪
- Coût de revient et prix de vente établis ([finances](../09_finances/cout_de_revient.md)).
- Processus de commande et d'expédition éprouvé ([production](../08_production/)).
- **Jalon** : première machine livrée et mise en service chez un client.

## V2 · Phase 6 : Autonomie du projet ⚪
À envisager seulement lorsque les ventes la justifient ([DEC-010](registre_decisions.md)) :
- Incorporation, avec règlement des parts de chacun.
- Partage des revenus selon la part de chacun, une fois les contributions remboursées ([entente](equipe_et_roles.md#entente-entre-collaborateurs)).
- Passage éventuel du dépôt en privé.

---

# Machine V1 (prototype 1)

| Phase | Période | Résultat |
|---|---|---|
| 0 : Concept ✅ | avant mars 2026 | Besoin défini, architecture ESP32 et ordinateur de supervision retenue |
| 1 : Prototype ✅ | mars à juin 2026 | Boîtier, carte de contrôle rév. A, câblage, installation ; première culture de laitue en juin 2026 |
| 2 : Instrumentation fiable ⏹ | arrêtée | La sonde de conductivité perturbait la mesure du pH : l'équipe passe à la V2 ([DEC-008](registre_decisions.md)) |

**Ce qu'il reste utile de faire sur la V1 :**
- [ ] Versionner le code et les sources KiCad existants (PO-01) : ils peuvent servir de base à la V2.

---

## Évolutions envisagées (non planifiées)
Mesure du niveau du réservoir et appoint d'eau automatique, détection de fuite, confirmation de débit, température et humidité de l'air, suivi du niveau des bidons de nutriments, caméra et suivi photographique de la croissance, alarmes et notifications, accès à distance, plusieurs zones de culture, nœuds supplémentaires.
