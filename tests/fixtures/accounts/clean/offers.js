export const PRODUCTS = `SELECT json_build_object('id', o.id,
    'buy_url', CASE WHEN p.status = 'available' THEN o.buy_url END) AS offer,
  json_build_object('slug', r.slug, 'buy_url', CASE WHEN p.status = 'available' THEN r.buy_url END) AS reseller
  FROM product p JOIN offer o ON o.id_product = p.id JOIN reseller r ON r.id_product = p.id`;
