// Staff equipment routes compose catalog, maintenance and reservation services under resource
// permissions.

import { Router } from 'express';
import type { Pool } from 'pg';
import { AppError, integerId, positiveId } from './domain.js';
import { authState, requireCsrf } from './middleware/auth.js';
import { requirePermission, requireStaffPermission } from './middleware/permissions.js';
import { EquipmentMaintenanceService } from './services/EquipmentMaintenanceService.js';
import { ReservationService } from './services/ReservationService.js';
import { ReservationModel } from './models/ReservationModel.js';
import { EquipmentCatalogService } from './services/EquipmentCatalogService.js';

/** Mounted after the /admin staff gate, and every route also names staff status itself. */
export function equipmentManagement(pool: Pool, timeZone: string) {
  const routes = Router();
  const equipment = new EquipmentMaintenanceService(pool, timeZone);
  const catalog = new EquipmentCatalogService(pool, timeZone);
  const reservations = new ReservationService(pool, timeZone);
  const read = requireStaffPermission(pool, 'equipment', 'read');
  const update = requireStaffPermission(pool, 'equipment', 'update');
  const book = requirePermission(pool, 'reservation', 'update');
  routes.get('/admin/equipment', read, async (_req, res) => res.json({ data: await equipment.list() }));
  routes.get('/admin/equipment/catalog-options', read, async (_req, res) => res.json({ data: await catalog.options(authState(res).user) }));
  routes.post('/admin/equipment', requireStaffPermission(pool, 'equipment', 'create'), requireCsrf, async (req, res) => {
    res.status(201).json({ data: await catalog.save(authState(res).user.id, null, req.body) });
  });
  routes.put('/admin/equipment/:id', update, requireCsrf, async (req, res) => {
    res.json({ data: await catalog.save(authState(res).user.id, integerId(req.params.id, 'Equipment'), req.body) });
  });
  routes.get('/admin/equipment/:id/removal-blockers', requireStaffPermission(pool, 'equipment', 'delete'), async (req, res) => {
    res.json({ data: await catalog.blockers(integerId(req.params.id, 'Equipment')) });
  });
  routes.delete('/admin/equipment/:id', requireStaffPermission(pool, 'equipment', 'delete'), requireCsrf, async (req, res) => {
    res.json({ data: await catalog.remove(authState(res).user.id, integerId(req.params.id, 'Equipment'), req.body) });
  });
  routes.post('/admin/equipment/:id/visibility', update, requireCsrf, async (req, res) => {
    res.json({ data: await catalog.setHidden(authState(res).user.id, integerId(req.params.id, 'Equipment'), req.body) });
  });
  routes.get('/admin/equipment/:id', read, async (req, res) => res.json({ data: await equipment.detail(integerId(req.params.id, 'Equipment'), authState(res).user) }));
  for (const action of ['outage', 'restore'] as const) routes.post(`/admin/equipment/:id/${action}`, update, requireCsrf, async (req, res) => {
    res.json({ data: await equipment.change(authState(res).user.id, integerId(req.params.id, 'Equipment'), req.body, action === 'restore') });
  });
  routes.get('/admin/equipment/:id/bookings', read, requirePermission(pool, 'reservation', 'read'), async (req, res) => {
    const offset = req.query.offset === undefined || req.query.offset === '0' ? 0 : positiveId(req.query.offset, 'Offset');
    if (offset > 1_000_000) throw new AppError(400, 'INVALID_INPUT', 'Invalid offset.');
    const items = await new ReservationModel(pool, timeZone).upcomingEquipment(integerId(req.params.id, 'Equipment'), offset);
    res.json({ data: { items: items.slice(0, 50), nextOffset: items.length > 50 ? offset + 50 : null } });
  });
  for (const action of ['review-move', 'move'] as const) routes.post(`/admin/equipment/:id/bookings/:bookingId/${action}`, read, book, requireCsrf, async (req, res) => {
    res.json({ data: await reservations.update(authState(res).user.id, integerId(req.params.bookingId, 'Booking'), {
      equipmentId: integerId(req.body.equipmentId, 'Equipment'), expectedRevision: req.body.expectedRevision, expectedPrice: req.body.expectedPrice,
    }, { sourceEquipmentId: integerId(req.params.id, 'Equipment'), preview: action === 'review-move', expectedRate: req.body.expectedRate }) });
  });
  routes.post('/admin/equipment/:id/bookings/:bookingId/cancel', read, book, requireCsrf, async (req, res) => {
    res.json({ data: await reservations.cancelAny(authState(res).user.id, integerId(req.params.bookingId, 'Booking'), {
      sourceEquipmentId: integerId(req.params.id, 'Equipment'), expectedRevision: req.body.expectedRevision,
    }) });
  });
  return routes;
}
