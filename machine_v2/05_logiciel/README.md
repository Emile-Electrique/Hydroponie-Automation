# V2 · 05 · Logiciel

Le code de la V2 n'est pas commencé dans le dépôt. La **[fiche Modbus du capteur PHEC](capteur_phec_modbus.md)** contient tout ce qu'il faut pour écrire sa lecture. Les fonctions attendues et une structure de code proposée sont décrites dans la [section logicielle de la V1](../../machine_v1/05_logiciel/README.md).

## À faire
- [ ] Versionner d'abord le code existant dans `machine_v1/05_logiciel/` (PO-01), puis en copier ici ce qui est repris.
- [ ] Écrire la lecture du capteur PHEC : CRC, valeurs signées, délai d'attente, mesure invalide en cas d'erreur.
- [ ] Réserver les trames d'étalonnage à une action volontaire de l'utilisateur.
- [ ] Documenter le protocole entre le contrôleur et le serveur.
