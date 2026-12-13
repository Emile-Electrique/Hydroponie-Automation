/**
 * BOM interactive de la machine, pour Google Sheets.
 *
 * Installation : voir le README de ce dossier.
 *  1. construireBom() : crée les onglets « BOM », « Résumé » et « Liens » (une seule fois).
 *  2. Menu « BOM » : vérifier les liens, ou activer la vérification quotidienne.
 *
 * Le script n'a accès qu'à la feuille dans laquelle il est collé :
 * @OnlyCurrentDoc
 */

const ONGLET_BOM = 'BOM';
const ONGLET_RESUME = 'Résumé';
const ONGLET_LIENS = 'Liens';
const DERNIERE_LIGNE = 200;

// Ces sites publient leur prix de gros : on lit leur stock, mais pas leur prix.
const SITES_PRIX_DE_GROS = ['lcsc.com'];
// Ces sites répondent « 200 OK » même si le produit n'existe pas : sans fiche produit dans la page, le lien est douteux.
const SITES_SANS_404 = ['lcsc.com'];

const COLONNES = [
  // [titre, largeur, calculée ?, note]
  ['ID', 80, false, 'Couleur : 🔴 bloquant, 🟠 à revoir, 🟢 tout est à jour.'],
  ['Catégorie', 110, false, ''],
  ['Désignation', 300, false, ''],
  ['Fabricant / référence', 170, false, ''],
  ['Fournisseur', 120, false, ''],
  ["Lien d'achat", 200, false, 'Coller ici l’adresse complète de la page du produit.'],
  ['État du lien', 170, true, 'Calculé. Mis à jour par le menu BOM > Vérifier les liens.'],
  ['Stock constaté', 120, false, 'À choisir après avoir ouvert la page du produit.'],
  ['État du stock', 170, true, 'Calculé. « (auto) » : lu sur le site du fournisseur. Devient orange quand la vérification est trop ancienne.'],
  ['Qté / machine', 80, false, ''],
  ['Prix unitaire', 90, false, 'Hors taxes, dans la devise de la colonne suivante.'],
  ['Devise', 70, false, ''],
  ['État du prix', 210, true, 'Calculé. « Site » : prix lu sur le site du fournisseur, différent du vôtre.'],
  ['Prix et stock vérifiés le', 120, false, 'Se remplit seul quand on change le stock ou le prix. Toujours vérifier les deux ensemble.'],
  ['Total (CAD)', 100, true, 'Calculé : quantité × prix × nombre de machines (onglet Résumé).'],
  ['Statut', 110, false, ''],
  ['Remarques', 380, false, ''],
  // Colonnes masquées : valeurs lues sur le site du fournisseur, si la lecture est récente
  ['Stock lu', 100, true, ''],
  ['Prix lu', 80, true, ''],
  ['Devise lue', 80, true, ''],
];

// Position des colonnes (1 = A)
const C = { ID: 1, CATEGORIE: 2, LIEN: 6, ETAT_LIEN: 7, STOCK: 8, ETAT_STOCK: 9, QTE: 10, PRIX: 11, DEVISE: 12, ETAT_PRIX: 13, DATE: 14, TOTAL: 15, STATUT: 16, REMARQUES: 17, STOCK_LU: 18 };

const CATEGORIES = ['Électronique', 'Capteurs', 'Actionneurs', 'Câblage', 'Mécanique', 'Quincaillerie', 'Hydraulique', 'Consommables'];
const STOCKS = ['En stock', 'Stock faible', 'Rupture', 'Discontinué', 'Introuvable'];
const STATUTS = ['Validé', 'À confirmer', 'À choisir', 'Option', 'Hors machine', 'Retiré'];
const DEVISES = ['CAD', 'USD'];

// ID, catégorie, désignation, fabricant / référence, fournisseur, lien, quantité, statut, remarques
const PIECES = [
  ['CAP-201', 'Capteurs', 'Transmetteur 5-en-1 (pH, CE, température), RS485 Modbus, 9–24 V, rail DIN', 'PHEC Five-in-One (manuel V1.1)', '', '', 1, 'À confirmer', 'PO-18 : fournisseur, prix et version avec ou sans afficheur'],
  ['CAP-202', 'Capteurs', 'Électrode de pH, connecteur BNC, filetage G 3/4″, câble 5 m', '', 'Avec CAP-201', '', 1, 'À confirmer', 'Pièce d’usure : garantie de 3 mois'],
  ['CAP-203', 'Capteurs', 'Électrode de conductivité avec NTC 10 kΩ, filetage G 1/2″, câble 5 m', '', 'Avec CAP-201', '', 1, 'Validé', 'K = 1,0 (lue sur l’étiquette) : plafonne à 2 mS/cm'],
  ['ELE-201', 'Électronique', 'Module RS485 vers TTL, commutation automatique', 'Hutomwua', 'Amazon', 'https://www.amazon.ca/dp/B0CTR3VWSX', 1, 'Validé', 'Fonctionne en 3,3 V, jamais en 5 V'],
  ['ACT-201', 'Actionneurs', 'Pompe doseuse péristaltique 12 V c.c.', 'INTLLAB', 'Amazon', 'https://www.amazon.ca/dp/B07Q1C3PW2', 4, 'À confirmer', 'PO-26 : variante, débit et courant'],
  ['HYD-201', 'Hydraulique', 'Tube pour les lignes de dosage', '', 'Amazon', 'https://www.amazon.ca/dp/B0H6G4DDML', '', 'À confirmer', 'PO-26 : diamètres, matériau et longueur'],
  ['CON-001', 'Consommables', 'Solutions tampons pH 4,00 / 6,86 / 9,18 (lot)', '', '', '', 1, 'À confirmer', 'Étalonnage du pH'],
  ['CON-201', 'Consommables', 'Solution étalon de CE : 1408 µS/cm (électrode K = 1)', '', '', '', 1, 'À choisir', 'Utiliser exactement cette valeur'],
  ['CON-002', 'Consommables', 'Solution de conservation pour électrode de pH (KCl 3 M)', '', '', '', 1, 'À choisir', ''],
];

// ---------------------------------------------------------------------------
// Menu et automatismes
// ---------------------------------------------------------------------------

function onOpen() {
  // L'onglet s'appelait autrement au départ : on le renomme une seule fois (les formules suivent).
  const classeur = SpreadsheetApp.getActiveSpreadsheet();
  const ancien = classeur.getSheetByName('BOM V2');
  if (ancien && !classeur.getSheetByName(ONGLET_BOM)) ancien.setName(ONGLET_BOM);

  SpreadsheetApp.getUi().createMenu('BOM')
    .addItem('Vérifier les liens maintenant', 'verifierLiens')
    .addItem('Activer la vérification quotidienne', 'activerVerificationQuotidienne')
    .addItem('Désactiver la vérification quotidienne', 'desactiverVerificationQuotidienne')
    .addToUi();
}

/** Date la vérification quand on change le stock ou le prix, et complète les formules des nouvelles lignes. */
function onEdit(e) {
  const plage = e.range;
  const feuille = plage.getSheet();
  if (feuille.getName() !== ONGLET_BOM) return;
  const col1 = plage.getColumn();
  const col2 = plage.getLastColumn();
  const touche = (c) => c >= col1 && c <= col2;
  for (let ligne = Math.max(2, plage.getRow()); ligne <= Math.min(plage.getLastRow(), feuille.getMaxRows()); ligne++) {
    if ((touche(C.STOCK) || touche(C.PRIX)) && !touche(C.DATE)) {
      const vide = feuille.getRange(ligne, C.STOCK).isBlank() && feuille.getRange(ligne, C.PRIX).isBlank();
      feuille.getRange(ligne, C.DATE).setValue(vide ? '' : aujourdhui());
    }
    if (touche(C.ID) && feuille.getRange(ligne, C.ETAT_LIEN).getFormula() === '') poserFormules(feuille, ligne);
  }
}

function activerVerificationQuotidienne() {
  desactiverVerificationQuotidienne();
  ScriptApp.newTrigger('verifierLiens').timeBased().everyDays(1).atHour(6).create();
  SpreadsheetApp.getActiveSpreadsheet().toast('Les liens seront vérifiés chaque matin.', 'BOM');
}

function desactiverVerificationQuotidienne() {
  ScriptApp.getProjectTriggers()
    .filter((t) => t.getHandlerFunction() === 'verifierLiens')
    .forEach((t) => ScriptApp.deleteTrigger(t));
}

function aujourdhui() {
  const d = new Date();
  return new Date(d.getFullYear(), d.getMonth(), d.getDate());
}

// ---------------------------------------------------------------------------
// Vérification des liens
// ---------------------------------------------------------------------------

function verifierLiens() {
  const classeur = SpreadsheetApp.getActiveSpreadsheet();
  const bom = classeur.getSheetByName(ONGLET_BOM);
  const liens = classeur.getSheetByName(ONGLET_LIENS);
  if (!bom || !liens) throw new Error('Exécuter construireBom() d’abord.');

  const domaines = String(classeur.getRangeByName('DOMAINES_MANUELS').getValue())
    .split(',').map((d) => d.trim().toLowerCase()).filter(String);
  const urls = [...new Set(
    bom.getRange(2, C.LIEN, bom.getMaxRows() - 1, 1).getValues().map((l) => String(l[0]).trim()).filter(String)
  )];

  const maintenant = new Date();
  const resultats = urls.map((url) => {
    const r = verifierUrl(url, domaines);
    return [url, r.code, r.etat, maintenant, r.detail, r.stock || '', r.prix || '', r.devise || ''];
  });

  liens.getRange(2, 1, liens.getMaxRows() - 1, 8).clearContent();
  if (resultats.length) liens.getRange(2, 1, resultats.length, 8).setValues(resultats);

  const morts = resultats.filter((r) => r[2].startsWith('🔴')).length;
  classeur.toast(urls.length + ' lien(s) vérifié(s), ' + morts + ' mort(s).', 'BOM');
}

function verifierUrl(url, domainesManuels) {
  if (!/^https?:\/\/[^\s/]+/i.test(url)) return { code: '', etat: '🔴 Adresse invalide', detail: 'Doit commencer par http:// ou https://' };
  const hote = hoteDe(url);
  if (dansDomaines(hote, domainesManuels)) {
    return { code: '', etat: '👁 À ouvrir à la main', detail: 'Ce site bloque les vérifications automatiques' };
  }

  const vues = {};
  let adresse = url;
  try {
    for (let saut = 0; saut < 8; saut++) {
      if (vues[adresse]) return { code: '', etat: '👁 À ouvrir à la main', detail: 'Redirection en boucle' };
      vues[adresse] = true;
      const reponse = UrlFetchApp.fetch(adresse, { muteHttpExceptions: true, followRedirects: false });
      const code = reponse.getResponseCode();
      if (code >= 300 && code < 400) {
        const entetes = reponse.getHeaders();
        const suite = entetes['Location'] || entetes['location'];
        if (!suite) return { code: code, etat: '👁 À ouvrir à la main', detail: 'Redirection sans destination' };
        adresse = resoudreAdresse(adresse, String(suite));
        continue;
      }
      const resultat = classerReponse(code, url, adresse);
      if (!resultat.etat.startsWith('🟢')) return resultat;
      const produit = lireProduit(reponse.getContentText());
      if (!produit.trouve && dansDomaines(hote, SITES_SANS_404)) {
        return { code: code, etat: '🟠 Produit introuvable ?', detail: 'La page existe, mais ne contient aucune fiche produit' };
      }
      resultat.stock = produit.stock;
      if (!dansDomaines(hote, SITES_PRIX_DE_GROS)) {
        resultat.prix = produit.prix;
        resultat.devise = produit.devise;
      }
      return resultat;
    }
    return { code: '', etat: '👁 À ouvrir à la main', detail: 'Trop de redirections' };
  } catch (erreur) {
    const message = String(erreur && erreur.message || erreur);
    return /DNS/i.test(message)
      ? { code: '', etat: '🔴 Mort', detail: 'Site introuvable' }
      : { code: '', etat: '🟠 Injoignable', detail: message.slice(0, 200) };
  }
}

function classerReponse(code, urlDepart, urlFinale) {
  if (code === 404 || code === 410) return { code: code, etat: '🔴 Mort', detail: 'Page supprimée' };
  if (code >= 200 && code < 300) {
    // Beaucoup de boutiques renvoient vers l'accueil quand un produit disparaît.
    if (urlFinale !== urlDepart && cheminDe(urlFinale) === '' && cheminDe(urlDepart) !== '') {
      return { code: code, etat: '🟠 Renvoie à l’accueil', detail: 'Le produit n’existe probablement plus' };
    }
    return { code: code, etat: '🟢 Actif', detail: urlFinale === urlDepart ? '' : 'Redirigé vers ' + urlFinale };
  }
  if (code === 400 || code >= 500 && code !== 503) return { code: code, etat: '🟠 Injoignable', detail: 'Erreur du site' };
  return { code: code, etat: '👁 À ouvrir à la main', detail: 'Le site refuse la vérification automatique' };
}

/**
 * Lit le stock et le prix publiés au format schema.org (JSON-LD), quand le site en fournit.
 * En cas de doute (plusieurs prix ou plusieurs disponibilités), ne renvoie rien : la vérification reste manuelle.
 */
function lireProduit(html) {
  const vide = { trouve: false, stock: '', prix: '', devise: '' };
  const blocs = html.match(/<script[^>]*application\/ld\+json[^>]*>[\s\S]*?<\/script>/gi) || [];
  for (const bloc of blocs) {
    let donnees;
    try {
      donnees = JSON.parse(bloc.replace(/^<script[^>]*>/i, '').replace(/<\/script>$/i, ''));
    } catch (erreur) {
      continue;
    }
    const noeuds = [].concat(donnees && donnees['@graph'] || donnees);
    const produit = noeuds.find((x) => x && [].concat(x['@type']).includes('Product') && x.offers);
    if (!produit) continue;

    const offres = [].concat(produit.offers).filter((o) => o && o['@type'] !== 'AggregateOffer');
    const unique = (valeurs) => { const u = [...new Set(valeurs)]; return u.length === 1 ? u[0] : ''; };
    const etat = unique(offres.map((o) => String(o.availability || '').split('/').pop()));
    const correspondance = { InStock: 'En stock', LimitedAvailability: 'Stock faible', OutOfStock: 'Rupture', SoldOut: 'Rupture', BackOrder: 'Rupture', Discontinued: 'Discontinué' };
    const prix = Number(unique(offres.map((o) => Number(o.price))));
    const devise = unique(offres.map((o) => String(o.priceCurrency || '')));
    return { trouve: true, stock: correspondance[etat] || '', prix: prix > 0 && devise ? prix : '', devise: prix > 0 ? devise : '' };
  }
  return vide;
}

function dansDomaines(hote, domaines) {
  return domaines.some((d) => hote === d || hote.endsWith('.' + d));
}

function hoteDe(url) {
  return url.replace(/^https?:\/\//i, '').split(/[/?#]/)[0].split('@').pop().split(':')[0].toLowerCase();
}

function cheminDe(url) {
  return url.replace(/^https?:\/\/[^/?#]*/i, '').split(/[?#]/)[0].replace(/\/+$/, '');
}

function resoudreAdresse(base, suite) {
  if (/^https?:\/\//i.test(suite)) return suite;
  const origine = base.match(/^https?:\/\/[^/?#]+/i)[0];
  if (suite.startsWith('//')) return base.split(':')[0] + ':' + suite;
  if (suite.startsWith('/')) return origine + suite;
  return origine + base.slice(origine.length).split(/[?#]/)[0].replace(/[^/]*$/, '').replace(/^$/, '/') + suite;
}

// ---------------------------------------------------------------------------
// Formules (le « ; » est accepté quelle que soit la langue de la feuille)
// ---------------------------------------------------------------------------

function formules(r) {
  const colonneLiens = (c) => ONGLET_LIENS + '!$' + c + '$2:$' + c + '$1000';
  const chercher = (c, defaut) => 'XLOOKUP($F' + r + ';' + colonneLiens('A') + ';' + colonneLiens(c) + ';' + defaut + ')';
  // Valeur lue automatiquement, ignorée si la dernière vérification des liens est trop ancienne
  const lu = (c) => '=IF($F' + r + '="";"";IF(TODAY()-N(' + chercher('D', '0') + ')<=DELAI_JOURS;' + chercher(c, '""') + ';""))';

  const exclu = 'OR($P' + r + '="Option";$P' + r + '="Hors machine";$P' + r + '="Retiré")';
  const recent = 'AND(ISNUMBER($N' + r + ');TODAY()-$N' + r + '<=DELAI_JOURS)';
  const debut = '=IF($A' + r + '="";"";IF(' + exclu + ';"—";';
  const lien = chercher('C', '"⚪ Pas encore vérifié"');
  const stock = '$H' + r;
  const prix = '$K' + r;
  const stockLu = '$R' + r;
  const prixLu = '$S' + r;
  const deviseLue = '$T' + r;
  const rouge = (x) => 'OR(' + x + '="Rupture";' + x + '="Discontinué";' + x + '="Introuvable")';
  const couleur = (x) => 'IF(' + rouge(x) + ';"🔴 "&' + x + ';IF(' + x + '="Stock faible";"🟡 "&' + x + ';"🟢 "&' + x + '))';

  return {
    lien: debut + 'IF($F' + r + '="";"⚪ Aucun lien";IF(' + stock + '="Introuvable";"🔴 Mort";IF(' + lien
      + '="👁 À ouvrir à la main";IF(' + recent + ';"🟢 Vu à la main";"🟠 À ouvrir à la main");' + lien + ')))))',
    // Ordre de confiance : vérification manuelle récente, puis lecture automatique, puis ancienne vérification manuelle
    stock: debut + 'IF(AND(' + stock + '<>"";' + recent + ');' + couleur(stock) + ';IF(' + stockLu + '<>"";' + couleur(stockLu) + '&" (auto)";IF('
      + stock + '="";"⚪ À vérifier";IF(' + rouge(stock) + ';"🔴 "&' + stock + ';"🟠 À revérifier"))))))',
    prix: debut + 'IF(NOT(ISNUMBER(' + prix + '));"🔴 Manquant"&IF(' + prixLu + '="";"";" (site : "&' + prixLu + '&" "&' + deviseLue + '&")");IF(AND('
      + prixLu + '<>"";' + deviseLue + '=$L' + r + ');IF(ROUND(' + prix + ';2)=ROUND(N(' + prixLu + ');2);"🟢 À jour (auto)";"🟠 Site : "&' + prixLu + '&" "&' + deviseLue
      + ');IF(' + recent + ';"🟢 À jour";"🟠 À revérifier")))))',
    total: '=IF(OR($A' + r + '="";' + exclu + ';NOT(ISNUMBER($J' + r + '));NOT(ISNUMBER(' + prix + ')));"";IFERROR($J' + r + '*' + prix
      + '*NB_MACHINES*IF($L' + r + '="USD";TAUX_USD;1);"Taux ?"))',
    lus: [lu('F'), lu('G'), lu('H')],
  };
}

function poserFormules(feuille, ligne) {
  const f = formules(ligne);
  feuille.getRange(ligne, C.ETAT_LIEN).setFormula(f.lien);
  feuille.getRange(ligne, C.ETAT_STOCK).setFormula(f.stock);
  feuille.getRange(ligne, C.ETAT_PRIX).setFormula(f.prix);
  feuille.getRange(ligne, C.TOTAL).setFormula(f.total);
  feuille.getRange(ligne, C.STOCK_LU, 1, 3).setFormulas([f.lus]);
}

/** Contenu de l'onglet Résumé : [cellule, valeur ou formule]. */
function contenuResume() {
  const b = (col) => "'" + ONGLET_BOM + "'!$" + col + '$2:$' + col + '$' + DERNIERE_LIGNE;
  const cellules = [
    ['A1', 'BOM de la machine : résumé'],
    ['A3', 'Réglages (cellules jaunes modifiables)'],
    ['A4', 'Nombre de machines'], ['B4', 1],
    ['A5', 'Jours avant de revérifier prix et stock'], ['B5', 30],
    ['A6', 'Taux USD → CAD'], ['B6', '=IFERROR(GOOGLEFINANCE("CURRENCY:USDCAD");"")'],
    ['A7', 'Sites à vérifier à la main'], ['B7', 'amazon.ca, amazon.com, amzn.to, a.co'],
    ['A9', 'Coût des pièces (avant taxes et livraison)'],
    ['A10', 'Pour une machine (CAD)'], ['B10', '=IF(N(NB_MACHINES)>0;B11/NB_MACHINES;"")'],
    ['A11', 'Pour toutes les machines (CAD)'], ['B11', '=SUM(' + b('O') + ')'],
    ['A12', 'Pièces sans prix ou sans quantité'],
    ['B12', '=SUMPRODUCT((' + b('M') + '<>"")*(' + b('M') + '<>"—")*(' + b('O') + '=""))'],
    ['A13', '=IF(B12>0;"⚠️ Total incomplet : "&B12&" pièce(s) ne sont pas comptées";"✅ Toutes les pièces sont comptées")'],
    ['A15', 'Catégorie'], ['B15', 'Pièces'], ['C15', 'Coût (CAD)'],
  ];
  CATEGORIES.forEach((nom, i) => {
    const r = 16 + i;
    cellules.push(['A' + r, nom], ['B' + r, '=COUNTIF(' + b('B') + ';A' + r + ')'], ['C' + r, '=SUMIF(' + b('B') + ';A' + r + ';' + b('O') + ')']);
  });
  cellules.push(['A26', 'Indicateurs'], ['B26', 'Liens'], ['C26', 'Stock'], ['D26', 'Prix']);
  [['🟢', 'À jour'], ['🟡', 'Stock faible'], ['🟠', 'À revoir'], ['🔴', 'Bloquant'], ['⚪', 'Pas encore vérifié']].forEach((e, i) => {
    const r = 27 + i;
    cellules.push(['A' + r, e[0] + ' ' + e[1]]);
    [['B', 'G'], ['C', 'I'], ['D', 'M']].forEach((p) => cellules.push([p[0] + r, '=COUNTIF(' + b(p[1]) + ';"' + e[0] + '*")']));
  });
  cellules.push(
    ['A33', 'Pièces à traiter'], ['A34', 'ID'], ['B34', 'Désignation'], ['C34', 'Lien'], ['D34', 'Stock'], ['E34', 'Prix'],
    ['A35', "=IFERROR(CHOOSECOLS(FILTER('" + ONGLET_BOM + "'!$A$2:$M$" + DERNIERE_LIGNE + ';REGEXMATCH(' + b('G') + '&' + b('I') + '&' + b('M') + ';"🔴|🟠|⚪"));1;3;7;9;13);"✅ Rien à traiter")']
  );
  return cellules;
}

// ---------------------------------------------------------------------------
// Construction (une seule fois)
// ---------------------------------------------------------------------------

function construireBom() {
  const classeur = SpreadsheetApp.getActiveSpreadsheet();
  if (!classeur) throw new Error('Ce projet n’est rattaché à aucune feuille. Ouvrir la feuille Google Sheets, puis Extensions > Apps Script, et y coller le script.');
  [ONGLET_BOM, ONGLET_RESUME, ONGLET_LIENS].forEach((nom) => {
    if (classeur.getSheetByName(nom)) {
      throw new Error('L’onglet « ' + nom + ' » existe déjà. Rien n’a été modifié. Pour repartir de zéro, le renommer ou le supprimer, puis relancer.');
    }
  });

  // Réutilise le premier onglet s'il est vide, pour que le lien partagé ouvre directement la BOM.
  const premier = classeur.getSheets()[0];
  const ancienNom = premier.getName();
  const reutilise = premier.getLastRow() === 0 && premier.getLastColumn() === 0;
  const crees = [];
  const creer = (nom) => { const f = classeur.insertSheet(nom, classeur.getSheets().length); crees.push(f); return f; };

  try {
    const bom = reutilise ? premier.setName(ONGLET_BOM) : creer(ONGLET_BOM);
    const resume = creer(ONGLET_RESUME);
    const liens = creer(ONGLET_LIENS);
    construireLiens(liens);
    construireResume(classeur, resume); // avant la BOM : elle utilise ses plages nommées
    construireOngletBom(bom);
    SpreadsheetApp.flush();
    verifierLiens();
    classeur.setActiveSheet(bom);
  } catch (erreur) {
    // Ne laisse pas une construction à moitié faite.
    ['NB_MACHINES', 'DELAI_JOURS', 'TAUX_USD', 'DOMAINES_MANUELS'].forEach((nom) => { if (classeur.getRangeByName(nom)) classeur.removeNamedRange(nom); });
    crees.forEach((f) => classeur.deleteSheet(f));
    if (reutilise) {
      premier.getProtections(SpreadsheetApp.ProtectionType.RANGE).forEach((p) => p.remove());
      const filtre = premier.getFilter();
      if (filtre) filtre.remove();
      premier.clear().clearConditionalFormatRules();
      premier.getRange(1, 1, premier.getMaxRows(), premier.getMaxColumns()).clearDataValidations().clearNote();
      premier.setName(ancienNom);
    }
    throw erreur;
  }
}

function construireLiens(feuille) {
  feuille.getRange(1, 1, 1, 8).setValues([['Adresse', 'Code HTTP', 'État', 'Vérifié le', 'Détail', 'Stock lu', 'Prix lu', 'Devise lue']])
    .setFontWeight('bold').setBackground('#5f6368').setFontColor('#ffffff');
  feuille.getRange('D:D').setNumberFormat('yyyy-mm-dd hh:mm');
  feuille.setFrozenRows(1);
  [420, 90, 190, 140, 360, 110, 90, 90].forEach((largeur, i) => feuille.setColumnWidth(i + 1, largeur));
  feuille.setTabColor('#9aa0a6');
  feuille.protect().setWarningOnly(true).setDescription('Rempli par le script');
}

function construireResume(classeur, feuille) {
  classeur.setNamedRange('NB_MACHINES', feuille.getRange('B4'));
  classeur.setNamedRange('DELAI_JOURS', feuille.getRange('B5'));
  classeur.setNamedRange('TAUX_USD', feuille.getRange('B6'));
  classeur.setNamedRange('DOMAINES_MANUELS', feuille.getRange('B7'));
  contenuResume().forEach((c) => {
    const cellule = feuille.getRange(String(c[0]));
    if (String(c[1]).startsWith('=')) cellule.setFormula(String(c[1])); else cellule.setValue(c[1]);
  });
  feuille.getRange('A1').setFontSize(16).setFontWeight('bold');
  ['A3:E3', 'A9:E9', 'A15:E15', 'A26:E26', 'A34:E34'].forEach((p) => feuille.getRange(p).setFontWeight('bold').setBackground('#1f4e3d').setFontColor('#ffffff'));
  feuille.getRange('A33').setFontWeight('bold').setFontSize(12);
  feuille.getRange('B4:B7').setBackground('#fff8e1').setHorizontalAlignment('left');
  feuille.getRange('B6').setNumberFormat('0.0000');
  feuille.getRange('B10:B11').setNumberFormat('#,##0.00').setFontWeight('bold').setFontSize(12);
  feuille.getRange('C16:C23').setNumberFormat('#,##0.00');
  feuille.getRange('A13').setFontWeight('bold');
  feuille.getRange('B4').setDataValidation(SpreadsheetApp.newDataValidation().requireNumberGreaterThanOrEqualTo(1).setHelpText('Un nombre de 1 ou plus').build());
  feuille.getRange('B5').setDataValidation(SpreadsheetApp.newDataValidation().requireNumberGreaterThanOrEqualTo(1).setHelpText('Un nombre de jours').build());
  [270, 330, 190, 170, 150].forEach((largeur, i) => feuille.setColumnWidth(i + 1, largeur));
  feuille.setHiddenGridlines(true);
  feuille.setTabColor('#1f4e3d');
  feuille.setConditionalFormatRules(reglesEtat([feuille.getRange('C35:E234')]));
}

function construireOngletBom(feuille) {
  const n = DERNIERE_LIGNE - 1;
  if (feuille.getMaxRows() < DERNIERE_LIGNE) feuille.insertRowsAfter(feuille.getMaxRows(), DERNIERE_LIGNE - feuille.getMaxRows());
  if (feuille.getMaxColumns() < COLONNES.length) feuille.insertColumnsAfter(feuille.getMaxColumns(), COLONNES.length - feuille.getMaxColumns());

  const entete = feuille.getRange(1, 1, 1, COLONNES.length);
  entete.setValues([COLONNES.map((c) => c[0])]).setNotes([COLONNES.map((c) => String(c[3]))])
    .setBackgrounds([COLONNES.map((c) => (c[2] ? '#5f6368' : '#1f4e3d'))])
    .setFontColor('#ffffff').setFontWeight('bold').setVerticalAlignment('middle').setWrap(true);
  COLONNES.forEach((c, i) => feuille.setColumnWidth(i + 1, Number(c[1])));
  feuille.setRowHeight(1, 42);
  feuille.setFrozenRows(1);
  feuille.setFrozenColumns(3);
  feuille.setTabColor('#34a853');

  const corps = feuille.getRange(2, 1, n, COLONNES.length);
  corps.setVerticalAlignment('middle');
  feuille.getRange(2, C.LIEN, n, 1).setWrapStrategy(SpreadsheetApp.WrapStrategy.CLIP);
  feuille.getRange(2, 3, n, 1).setWrap(true);
  feuille.getRange(2, C.REMARQUES, n, 1).setWrap(true);
  feuille.getRange(2, C.PRIX, n, 1).setNumberFormat('#,##0.00');
  feuille.getRange(2, C.TOTAL, n, 1).setNumberFormat('#,##0.00');
  feuille.getRange(2, C.DATE, n, 1).setNumberFormat('yyyy-mm-dd');

  PIECES.forEach((p, i) => {
    const r = i + 2;
    feuille.getRange(r, 1, 1, 6).setValues([p.slice(0, 6)]);
    feuille.getRange(r, C.QTE).setValue(p[6]);
    feuille.getRange(r, C.DEVISE).setValue('CAD');
    feuille.getRange(r, C.STATUT, 1, 2).setValues([[p[7], p[8]]]);
  });

  // Formules sur toutes les lignes : une pièce ajoutée à la suite est prise en compte tout de suite.
  const lignes = Array.from({ length: n }, (_, i) => formules(i + 2));
  feuille.getRange(2, C.ETAT_LIEN, n, 1).setFormulas(lignes.map((f) => [f.lien]));
  feuille.getRange(2, C.ETAT_STOCK, n, 1).setFormulas(lignes.map((f) => [f.stock]));
  feuille.getRange(2, C.ETAT_PRIX, n, 1).setFormulas(lignes.map((f) => [f.prix]));
  feuille.getRange(2, C.TOTAL, n, 1).setFormulas(lignes.map((f) => [f.total]));
  feuille.getRange(2, C.STOCK_LU, n, 3).setFormulas(lignes.map((f) => f.lus));
  feuille.hideColumns(C.STOCK_LU, 3);

  const liste = (valeurs, strict) => SpreadsheetApp.newDataValidation().requireValueInList(valeurs, true).setAllowInvalid(!strict).build();
  feuille.getRange(2, C.CATEGORIE, n, 1).setDataValidation(liste(CATEGORIES, true));
  feuille.getRange(2, C.STOCK, n, 1).setDataValidation(liste(STOCKS, true));
  feuille.getRange(2, C.DEVISE, n, 1).setDataValidation(liste(DEVISES, true));
  feuille.getRange(2, C.STATUT, n, 1).setDataValidation(liste(STATUTS, true));
  feuille.getRange(2, C.QTE, n, 2).setDataValidation(SpreadsheetApp.newDataValidation().requireNumberGreaterThanOrEqualTo(0).setHelpText('Un nombre').build());
  feuille.getRange(2, C.DATE, n, 1).setDataValidation(SpreadsheetApp.newDataValidation().requireDate().setHelpText('Une date : AAAA-MM-JJ').build());

  const ids = feuille.getRange(2, C.ID, n, 1);
  const surId = (formule, fond) => SpreadsheetApp.newConditionalFormatRule().whenFormulaSatisfied(formule).setBackground(fond).setBold(true).setRanges([ids]).build();
  const etats = '$G2&$I2&$M2';
  feuille.setConditionalFormatRules([
    SpreadsheetApp.newConditionalFormatRule().whenFormulaSatisfied('=OR($P2="Option";$P2="Hors machine";$P2="Retiré")').setFontColor('#9aa0a6').setRanges([corps]).build(),
    surId('=REGEXMATCH(' + etats + ';"🔴")', '#f4c7c3'),
    surId('=REGEXMATCH(' + etats + ';"🟠|⚪")', '#fde3bf'),
    surId('=REGEXMATCH(' + etats + ';"🟡|🟢")', '#c8e6c9'),
  ].concat(reglesEtat([C.ETAT_LIEN, C.ETAT_STOCK, C.ETAT_PRIX].map((c) => feuille.getRange(2, c, n, 1)))));

  [C.ETAT_LIEN, C.ETAT_STOCK, C.ETAT_PRIX, C.TOTAL].forEach((c) => feuille.getRange(2, c, n, 1).protect().setWarningOnly(true).setDescription('Colonne calculée'));
  feuille.getRange(1, 1, DERNIERE_LIGNE, C.REMARQUES).createFilter();
}

function reglesEtat(plages) {
  return [['🔴', '#f4c7c3'], ['🟠', '#fde3bf'], ['🟡', '#fff2cc'], ['🟢', '#d9ead3'], ['⚪', '#eceff1']].map((e) =>
    SpreadsheetApp.newConditionalFormatRule().whenTextStartsWith(e[0]).setBackground(e[1]).setRanges(plages).build());
}
