"""Append-only, typed causal records in compact .ctr files."""

from __future__ import annotations
from trace_clock import boundary

from collections import deque
from functools import lru_cache
import hashlib
import json
import os
from pathlib import Path
from trace_codec import (CompactTraceWriter, iter_payloads, iter_records, iter_storage_records,
                         PACKED_DIGEST, COVERAGE_DIGEST)
from trace_packing import (PreparedEvent, RecentEvents, COVERAGE_RULE, BASELINE_RULE, PRICE_IDLE_RULE,
                           GINI_ZERO_RULE, GINI_RETAIN_RULE, DISEASE_EMPTY_RULE,
                           TAX_EMPTY_RULE, freeze, _same)
from trace_json_capture import subject_json


SCHEMA_VERSION = 1
PERSON_FLOW_KINDS = frozenset(('birth', 'person_died', 'person_role_conversion',
    'migration_departure', 'migration_arrival', 'enlisted_person_departure',
    'enlisted_person_arrival', 'scenario_person_departure', 'scenario_person_arrival'))


@lru_cache(maxsize=32768, typed=True)
def _entity_subject_key(kind, ident):
    return json.dumps({'type': kind, 'id': ident}, sort_keys=True)


@lru_cache(maxsize=32768, typed=True)
def _good_subject_key(kind, ident, good):
    return json.dumps({'type': kind, 'id': ident, 'good': good}, sort_keys=True)


def _subject_key(subject):
    if subject is None:
        return None
    if type(subject) is dict and len(subject) == 2 and 'id' in subject and 'type' in subject:
        val_id = subject['id']
        val_type = subject['type']
        if type(val_id) is int and type(val_type) is str and '"' not in val_type and '\\' not in val_type:
            return f'{{"id": {val_id}, "type": "{val_type}"}}'
        if type(val_id) is str and type(val_type) is str:
            return _entity_subject_key(val_type, val_id)
    if (type(subject) is dict and len(subject) == 3 and 'good' in subject
            and type(subject.get('type')) is str and type(subject.get('id')) is str
            and type(subject['good']) is str):
        # These two immutable shapes dominate snapshots; arbitrary subjects keep
        # the general JSON path, including nested objects and typed scalars.
        return _good_subject_key(subject['type'], subject['id'], subject['good'])
    return subject_json(subject)


class RunTrace:
    def __init__(self, path, run_id, *, seed=None, scenario=None, recent_limit=256,
                 storage_version=None, sparse=None, wilderness_policy=None):
        self.path = Path(path)
        if self.path.suffix != '.ctr':
            raise ValueError('causal trace path must end in .ctr')
        self.run_id = str(run_id)
        self.branch_id = 'main'
        self.recent = RecentEvents(maxlen=recent_limit)
        self._prepared_context_key = None
        self._prepared_context = None
        self._direct_templates = os.environ.get('COC_TRACE_TEMPLATES', '1') != '0'
        self.write_error = None
        self.count = 0
        self._digest = '0' * 64
        from bank_trace import BankTraceBook
        self.bank_book = BankTraceBook(self)
        from treasury_trace import TreasuryTraceBook
        self.treasury_book = TreasuryTraceBook(self)
        self._active_turn = None
        self._stock_closures = {}
        self._calculated = set()
        self._calculated_value_sources = {}
        self._calculated_values = {}
        self._latest_calculation_event_ids = {}
        self._latest_metric_event_ids = {}
        self._treasury_flows = {}
        self._price_mutations = {}
        self._person_flow_events = {}
        self._person_event_classes = {}
        self._previous_person_flow_events = {}
        self._turn_production_receipts = {}
        self._turn_production_events = {}
        self._turn_tile_production_events = {}
        self._turn_temporary_activity_events = {}
        self._turn_living_cost_events = {}
        self._latest_food_intake_events = {}
        self._latest_reference_price_events = {}
        self._technology_events = {}
        self._shipment_departure_events = {}
        self._shipment_arrival_events = {}
        self._shipment_events_by_kind = {}
        self._latest_shipment_events = {}
        self._recent_private_grain_purchase_events = deque(maxlen=2048)
        from trace_index import KnownEventIds
        self._known_event_ids = KnownEventIds(self.path)
        self.path.parent.mkdir(parents=True, exist_ok=True)
        if self.path.exists():
            raise FileExistsError(self.path)
        if storage_version is None:
            storage_version = (3 if os.environ.get('COC_TRACE_STORAGE') == 'legacy' else
                               4 if os.environ.get('COC_TRACE_COVERAGE', '1') == '0' else 5)
        if sparse is None:
            sparse = os.environ.get('COC_TRACE_SPARSE', '1') != '0'
        self._compact_writer = CompactTraceWriter(self.path, version=storage_version, sparse=sparse)
        from wilderness_trace import WildernessTrace, VERSION as WILDERNESS_VERSION
        policy=wilderness_policy or (os.environ.get('COC_TRACE_WILDERNESS','minimal') if storage_version==5 else 'full')
        if policy not in ('minimal','full'):raise ValueError('Unsupported wilderness capture policy')
        self.wilderness = WildernessTrace(self, storage_version==5 and policy=='minimal')
        self._append({'schema_version': SCHEMA_VERSION, 'record_class': 'metadata',
                      'run_id': self.run_id, 'branch_id': self.branch_id,
                      'seed': seed, 'scenario': scenario,
                      'capture_policy': WILDERNESS_VERSION if self.wilderness.enabled else 'full',
                      'storage_format': ({5:'grouped-state-coverage-v5',4:'packed-coverage-v4',3:'framed-deflate-blocks-v1'}[storage_version]),
                      **({'digest_scope': self._compact_writer.digest_scope} if storage_version >= 4 else {})})

    @property
    def digest(self):
        writer = getattr(self, '_compact_writer', None)
        if writer is not None and writer.version >= 4:
            if not writer._stream.closed: writer.flush_pending()
            return writer.digest
        return self.__dict__.get('_digest', self.__dict__.get('digest', '0' * 64))

    @property
    def event_count(self):
        """Actual stored events/groups; count retains expanded-view compatibility."""
        return self._compact_writer.event_count

    @property
    def identity_prefix(self):
        return self.run_id if self.branch_id == 'main' else f'{self.run_id}:{self.branch_id}'

    def __getstate__(self):
        state = dict(self.__dict__)
        state['_digest'] = self.digest
        state.pop('_compact_writer', None)
        return state

    def rebind(self, path, branch_id):
        """Attach restored state to a verified branch, never its saved parent."""
        self.path = Path(path)
        self.branch_id = branch_id
        self._known_event_ids.path = self.path
        self._compact_writer = CompactTraceWriter(self.path, resume=True)
        # Saved pre-policy runs must retain full capture when resumed. New
        # minimal runs pickle their policy, state anchors and consumed quotes.
        if not hasattr(self,'wilderness'):
            from wilderness_trace import WildernessTrace
            self.wilderness=WildernessTrace(self,False)
        self.bank_book.banks = {id(info['bank']): info for info in self.bank_book.banks.values()}
        book = self.treasury_book
        book.accounts = {('cash', id(info['agent'])) if info['bank'] is None else
                         ('deposit', id(info['agent']), id(info['bank'])): info
                         for info in book.accounts.values()}
        by_id = {info['id']: key for key, info in book.accounts.items()}
        for collection in (book.observed_memberships, book.opening_memberships):
            for rows in collection.values():
                for ident, metadata in rows.items():
                    metadata['key'] = by_id[ident]

    def _append(self, row):
        # No default=str: unsupported values are instrumentation errors.
        if self.write_error is not None:
            raise OSError(self.write_error)
        if self._compact_writer.version >= 4:
            self._compact_writer.append(row)
        else:
            payload = json.dumps(row, sort_keys=True, separators=(',', ':'), allow_nan=False)
            self._compact_writer.append(payload)
            self._digest = self._compact_writer.digest
        self.count += 1

    def _prepare(self, clock, sequence, rule, fields):
        if self.write_error is not None: raise OSError(self.write_error)
        key = (self.branch_id, clock.get('turn', 0), clock.get('epoch', 0), clock.get('phase', 'unknown'))
        if key != getattr(self, '_prepared_context_key', None):
            self._prepared_context = freeze(dict(schema_version=SCHEMA_VERSION, run_id=self.run_id,
                branch_id=self.branch_id, turn=key[1], epoch=key[2], phase=key[3]), [0])
            self._prepared_context_key = key
        if self._compact_writer.version == 5:
            try:
                row = self._compact_writer.append_coverage(self._prepared_context,rule,{**fields,'sequence':sequence})
            except OSError as error:
                self.write_error = str(error)
                raise
            self.count += 1
            return row
        return PreparedEvent(self._prepared_context, rule,
            {**fields, 'sequence': sequence, 'event_id': self.identity_prefix + ':' + str(sequence)})

    def _append_certificate(self, clock, sequence, rule, subject, metric_id, unit, value, causes=None, fields_extra=None):
        fields = dict(subject=subject, metric_id=metric_id, value_after=value)
        if unit is not None: fields['unit'] = unit
        fields.update(fields_extra or {})
        if causes is not None: fields['cause_event_ids'] = causes
        row = self._prepare(clock, sequence, rule, fields)
        event_id = self.identity_prefix + ':' + str(sequence); key = (metric_id, _subject_key(subject))
        try:
            if self._compact_writer.version != 5: self._append(row)
        except OSError as error: self.write_error = str(error)
        else:
            if self._compact_writer.version == 5: self._known_event_ids.add_virtual(event_id)
            else: self._known_event_ids.add(event_id)
            self._latest_metric_event_ids[key] = event_id
            self._calculated_value_sources[key] = event_id
            if rule == PRICE_IDLE_RULE:
                self._stock_closures[key] = (True, value)
                self._latest_reference_price_events[(str(subject['id']), str(subject['good']))] = event_id
            else:
                self._calculated.add(key); self._calculated_values[key] = value
                self._latest_calculation_event_ids[key] = event_id
        self.recent.append(row)
        return event_id

    def publish(self):
        """Flush a complete trace prefix and retain delayed I/O failures."""
        try:
            return self._compact_writer.publish()
        except OSError as exc:
            self.write_error = str(exc)
            raise

    def emit(self, clock, *, kind, record_class='observation', phase=None,
             subject=None, metric_id=None, before=None, after=None,
             unit=None, inputs=None, formula_id=None, constraints=None,
             cause_event_ids=None, **extra):
        sequence = clock['next']
        clock['next'] += 1
        if self._active_turn != boundary(clock):
            self._active_turn = boundary(clock)
            self.bank_book.start_turn(self._active_turn)
            self.treasury_book.start_turn(self._active_turn)
            self._stock_closures.clear()
            self._calculated.clear()
            self._calculated_value_sources.clear()
            self._calculated_values.clear()
            self._latest_calculation_event_ids.clear()
            self._latest_metric_event_ids.clear()
            self._treasury_flows.clear()
            self._price_mutations.clear()
            self._previous_person_flow_events = self._person_flow_events
            self._person_flow_events = {}
            self._person_event_classes = {}
            self._turn_production_receipts = {}
            self._turn_production_events = {}
            self._turn_tile_production_events = {}
            self._turn_temporary_activity_events = {}
            self._turn_living_cost_events = {}
            self._latest_food_intake_events = {}
        if (getattr(self, '_direct_templates', False) and self._compact_writer.version >= 4
                and record_class == 'calculation' and not extra and constraints is None
                and (phase is None or phase == clock.get('phase', 'unknown')) and subject is not None and 'id' in subject):
            if (kind == 'closing_active_disease_census' and metric_id == 'health.active_disease_cases'
                    and unit == 'people' and before is None and type(after) is int and after == 0
                    and subject.get('type') == 'tile' and 'disease' in subject
                    and formula_id == 'disease.count_active_cases.v1' and cause_event_ids is None
                    and inputs == {'sample_point':'closing_live_state','case_agent_ids':[], 'disease':subject['disease']}):
                return self._append_certificate(clock, sequence, DISEASE_EMPTY_RULE, subject, metric_id, unit, after)
            if (kind == 'tax_revenue_distribution_calculation' and metric_id == 'finance.tax_distribution'
                    and formula_id == 'fiscal.tax_distribution.v1' and type(before) is float and _same(before, after)
                    and _same(before, 0.0) and subject.get('type') == 'tile' and 'tax_tier' in subject
                    and isinstance(inputs, dict) and set(inputs) == {'turn','reason','tax_tier','opening_components','receipts','aggregation_rule'}
                    and inputs['receipts'] == [] and inputs['tax_tier'] == subject['tax_tier']
                    and inputs['aggregation_rule'] == 'opening plus receipt allocations; total uses receipt amount'
                    and set(inputs['opening_components']) == {'total','municipal','provincial','national'}
                    and all(_same(value,0.0) for value in inputs['opening_components'].values())):
                return self._append_certificate(clock, sequence, TAX_EMPTY_RULE, subject, metric_id, unit, after,
                    cause_event_ids, {'@tax_turn':inputs['turn'], '@tax_reason':inputs['reason']})
        if (getattr(self, '_direct_templates', False) and self._compact_writer.version >= 4
                and kind == 'gini_series_calculation' and record_class == 'calculation'
                and phase is None and not extra and constraints is None
                and type(before) in (int, float) and _same(before, after)
                and subject is not None and 'id' in subject and subject.get('type') == 'tile' and subject.get('good') is not None
                and metric_id == 'economy.gini' and unit == 'ratio'):
            good = subject['good']
            expected_zero = {'wilderness': True, 'sample_point': 'native_wilderness_history_write',
                             'history_rule': 'wilderness writer stores zero', 'output_good': good}
            expected_retain = {'previous_gini': before, 'sample_point': 'native_local_history_write',
                               'recomputed_this_turn': False, 'refresh_interval_turns': 10,
                               'initial_empty_series': False, 'output_good': good}
            rule = (GINI_ZERO_RULE if formula_id == 'gini.wilderness_zero.v1' and after == 0
                    and inputs == expected_zero else GINI_RETAIN_RULE
                    if formula_id == 'gini.retain_previous_value.v1' and inputs == expected_retain else None)
            if rule:
                return self._append_certificate(clock, sequence, rule, subject, metric_id, unit, after, cause_event_ids)
        row = {'schema_version': SCHEMA_VERSION, 'run_id': self.run_id,
               'branch_id': self.branch_id, 'event_id': (f'{self.run_id}:{sequence}' if self.branch_id == 'main'
                            else f'{self.run_id}:{self.branch_id}:{sequence}'),
               'sequence': sequence, 'turn': clock.get('turn', 0), 'epoch':clock.get('epoch',0),
               'phase': phase or clock.get('phase', 'unknown'),
               'kind': kind, 'record_class': record_class,
               'confidence': 'exact' if record_class in ('calculation', 'transfer', 'outcome')
               else 'unknown'}
        if subject is not None:
            row['subject'] = subject
        if metric_id is not None:
            row['metric_id'] = metric_id
        if before is not None:
            row['value_before'] = before
        if after is not None:
            row['value_after'] = after
        if isinstance(before, (int, float)) and isinstance(after, (int, float)):
            row['delta'] = after - before
        if unit is not None:
            row['unit'] = unit
        if inputs is not None:
            row['inputs'] = inputs
        if formula_id is not None:
            row['formula_id'] = formula_id
        if constraints is not None:
            row['constraints'] = constraints
        if cause_event_ids is not None:
            row['cause_event_ids'] = cause_event_ids
        row.update(extra)
        shipment_id = ((row.get('subject') or {}).get('id')
                       if (row.get('subject') or {}).get('type') == 'shipment'
                       else None)
        shipment_event_kind = (kind.removeprefix('route_shipment_')
                               if kind.startswith('route_shipment_') else None)
        if shipment_id is not None and shipment_event_kind is not None:
            previous_event_id = self._latest_shipment_events.get(str(shipment_id))
            if previous_event_id is not None:
                event_inputs = dict(row.get('inputs') or {})
                event_inputs['previous_route_event_id'] = previous_event_id
                row['inputs'] = event_inputs
                causes = list(row.get('cause_event_ids') or ())
                if previous_event_id not in causes:
                    causes.append(previous_event_id)
                row['cause_event_ids'] = causes
        if kind == 'route_shipment_departure':
            event_inputs = dict(row.get('inputs') or {})
            source_acquisition_event_ids = []
            source_acquisition_ids_missing = []
            source_shipment_event_ids = []
            for acquisition in event_inputs.get('source_acquisitions') or ():
                acquisition_event_id = (acquisition or {}).get(
                    'purchase_trace_event_id')
                if acquisition_event_id is None:
                    continue
                if acquisition_event_id in self._known_event_ids:
                    source_acquisition_event_ids.append(acquisition_event_id)
                else:
                    source_acquisition_ids_missing.append(acquisition_event_id)
            source_shipment_id = event_inputs.get('source_shipment_id')
            if source_shipment_id is not None and str(source_shipment_id) != str(shipment_id):
                source_arrival_id = self.shipment_event_id(source_shipment_id, 'arrival')
                if source_arrival_id is not None:
                    source_shipment_event_ids.append(source_arrival_id)
            event_inputs['source_acquisition_event_ids'] = source_acquisition_event_ids
            event_inputs['source_shipment_event_ids'] = source_shipment_event_ids
            event_inputs['source_acquisition_trace_status'] = (
                'linked' if source_acquisition_event_ids
                else 'referenced_trace_event_missing'
                if source_acquisition_ids_missing else 'no_trace_link_recorded')
            row['inputs'] = event_inputs
            causes = list(row.get('cause_event_ids') or ())
            for source_event_id in (source_acquisition_event_ids
                                    + source_shipment_event_ids):
                if source_event_id not in causes:
                    causes.append(source_event_id)
            if causes:
                row['cause_event_ids'] = causes
        if kind == 'route_shipment_arrival' and shipment_id is not None:
            departure_event_id = self._shipment_departure_events.get(str(shipment_id))
            if departure_event_id is not None:
                causes = list(row.get('cause_event_ids') or ())
                if departure_event_id not in causes:
                    causes.append(departure_event_id)
                row['cause_event_ids'] = causes
            event_inputs = dict(row.get('inputs') or {})
            event_inputs['departure_event_id'] = departure_event_id
            event_inputs['departure_link_status'] = (
                'linked' if departure_event_id is not None else 'departure_trace_missing')
            row['inputs'] = event_inputs
        if (formula_id == 'living.basket_prices_climate.v1'
                and (row.get('subject') or {}).get('type') == 'tile'):
            tile_id = str(row['subject'].get('id'))
            event_inputs = dict(row.get('inputs') or {})
            component_event_ids = {}
            for good_name in event_inputs.get('basket_component_goods', ()):
                source_event_id = self._latest_reference_price_events.get(
                    (tile_id, str(good_name)))
                component_event_ids[str(good_name)] = source_event_id
            event_inputs['component_price_event_ids'] = component_event_ids
            event_inputs['component_price_link_status'] = {
                good_name: ('linked' if source_event_id is not None
                            else 'no_prior_price_record')
                for good_name, source_event_id in component_event_ids.items()}
            row['inputs'] = event_inputs
            causes = list(row.get('cause_event_ids') or ())
            for source_event_id in component_event_ids.values():
                if source_event_id is not None and source_event_id not in causes:
                    causes.append(source_event_id)
            if causes:
                row['cause_event_ids'] = causes
        if formula_id is not None:
            from price_trace import replay_event
            replay = replay_event(row)
            if replay is not None:
                row['formula_replay'] = replay
                if not replay['matches']:
                    row['confidence'] = 'unknown'
        provenance_key = (metric_id, _subject_key(subject))
        if kind == 'price_bridge':
            self._stock_closures[provenance_key] = (
                row.get('explanation_status') == 'ordered_writes_reconciled', after)
        if record_class in ('calculation', 'transfer', 'outcome') and row.get(
                'formula_replay', {}).get('matches', True):
            self._calculated.add(provenance_key)
            if after is not None:
                self._calculated_values[provenance_key] = after
        if metric_id == 'goods.price' and record_class == 'calculation' and subject:
            price_key = (subject.get('id'), subject.get('good'))
            self._price_mutations.setdefault(price_key, []).append(row)
        if metric_id == 'finance.treasury_flow' and subject is not None:
            nation_id = subject.get('id') if subject.get('type') == 'nation' else None
            if nation_id is not None:
                flows = self._treasury_flows.setdefault(nation_id, [])
                flows.append({'event_id': row['event_id'], 'amount': after,
                              'kind': kind})
        try:
            self._append(row)
        except OSError as exc:
            self.write_error = str(exc)
        else:
            if (record_class in ('calculation','transfer','outcome') and metric_id is not None
                    and subject is not None and after is not None
                    and row.get('formula_replay',{}).get('matches',True)):
                self._calculated_value_sources[provenance_key] = row['event_id']
            if metric_id is not None and subject is not None:
                self._latest_metric_event_ids[provenance_key] = row['event_id']
            if (record_class == 'calculation' and metric_id is not None
                    and subject is not None):
                self._latest_calculation_event_ids[provenance_key] = row['event_id']
        if self.write_error is None and shipment_id is not None:
            if kind == 'route_shipment_departure':
                self._shipment_departure_events[str(shipment_id)] = row['event_id']
            elif kind == 'route_shipment_arrival':
                self._shipment_arrival_events[str(shipment_id)] = row['event_id']
            if shipment_event_kind is not None:
                self._shipment_events_by_kind.setdefault(str(shipment_id), {})[
                    shipment_event_kind] = row['event_id']
                self._latest_shipment_events[str(shipment_id)] = row['event_id']
        if self.write_error is None:
            self._known_event_ids.add(row['event_id'])
            if (metric_id == 'innovation.technology_known' and after == 1
                    and record_class == 'outcome'
                    and subject is not None):
                self._technology_events[(str(subject.get('id')),
                                         str(subject.get('tech_id')))] = row['event_id']
        if (self.write_error is None
                and (kind in PERSON_FLOW_KINDS
                     or metric_id in ('labor.occupation_change', 'labor.status_change', 'people.role'))):
            event_inputs = row.get('inputs') or {}
            event_subject = row.get('subject') or {}
            person_id = (event_inputs.get('agent_id')
                         if event_inputs.get('agent_id') is not None else
                         event_inputs.get('new_agent_id'))
            if person_id is None and event_subject.get('type') in ('agent', 'tile/agent'):
                person_id = event_subject.get('id')
            if person_id is not None:
                self._person_flow_events.setdefault(str(person_id), []).append(
                    row['event_id'])
                self._person_event_classes[row['event_id']] = (
                    'occupation' if metric_id == 'labor.occupation_change' else
                    'status' if metric_id == 'labor.status_change' else 'resident')
        if (self.write_error is None and metric_id == 'goods.production'
                and row.get('subject', {}).get('type') == 'agent'
                and row.get('subject', {}).get('good') is not None):
            key = (str(row['subject'].get('id')), str(row['subject']['good']))
            self._turn_production_events[key] = row['event_id']
            self._turn_production_receipts[row['event_id']] = row.get('value_after', 0)
        if (self.write_error is None and metric_id == 'goods.production'
                and kind == 'tile_production_total'
                and row.get('subject', {}).get('type') == 'tile'
                and row.get('subject', {}).get('good') is not None):
            key = (str(row['subject'].get('id')), str(row['subject']['good']))
            self._turn_tile_production_events[key] = row['event_id']
        if self.write_error is None and metric_id == 'goods.grain_transfer':
            transfer = ((row.get('inputs') or {}).get('transfer_contract') or {})
            payee = transfer.get('payee_account') or {}
            if (transfer.get('operation_type') == 'private_household_grain_sale'
                    and payee.get('id') is not None):
                self._recent_private_grain_purchase_events.append({
                    'agent_id': str(payee['id']), 'event_id': row['event_id'],
                    'turn': int(row.get('turn', 0)),
                    'food_units': int(transfer.get('amount', 0))})
        if (self.write_error is None and metric_id == 'labor.temporary_activity'
                and row.get('subject', {}).get('type') == 'agent'):
            self._turn_temporary_activity_events[
                str(row['subject'].get('id'))] = row['event_id']
        if (self.write_error is None and metric_id == 'goods.price'
                and row.get('subject', {}).get('type') == 'tile'
                and row.get('subject', {}).get('good') is not None):
            self._latest_reference_price_events[
                (str(row['subject'].get('id')), str(row['subject']['good']))] = row['event_id']
        if (self.write_error is None and metric_id == 'living.cost_of_living'
                and row.get('subject', {}).get('type') == 'tile'):
            self._turn_living_cost_events[str(row['subject'].get('id'))] = row['event_id']
        if (self.write_error is None and kind == 'household_food_intake'
                and row.get('subject', {}).get('type') == 'tile/agent'):
            agent_id = (row.get('inputs') or {}).get('agent_id')
            if agent_id is None:
                agent_id = row['subject'].get('id')
            if agent_id is not None:
                self._latest_food_intake_events[str(agent_id)] = row['event_id']
        self.recent.append(row)
        return row['event_id']

    def shipment_event_id(self, shipment_id, event_kind='arrival'):
        """Find the latest recorded route event for a shipment, if available."""
        if shipment_id is None:
            return None
        events = self._shipment_events_by_kind.get(str(shipment_id), {})
        if event_kind == 'latest':
            return self._latest_shipment_events.get(str(shipment_id))
        return events.get(event_kind)

    def latest_reference_price_event_id(self, tile_id, good_name):
        """Link a consumed price: observe quiet references, otherwise use the latest market source.

        Simulation calculations call this at consumption. Read-only inspectors
        query the published trace instead, so they cannot create observations.
        """
        frontier=getattr(self,'wilderness',None)
        tile=frontier.regions.get(str(tile_id)) if frontier else None
        if tile is not None and frontier.quiet(tile):
            return frontier.reference(tile,str(good_name))
        return self._latest_reference_price_events.get((str(tile_id), str(good_name)))

    def technology_event_id(self, nation_name, tech_id):
        """Find the latest knowledge addition, retaining links across turns."""
        return self._technology_events.get((str(nation_name), str(tech_id)))

    def turn_living_cost_event_id(self, tile_id):
        """Return the current-turn local basket calculation for one tile."""
        return self._turn_living_cost_events.get(str(tile_id))

    def food_intake_event_id(self, agent_id):
        """Return the current-turn food-intake calculation for one person."""
        return self._latest_food_intake_events.get(str(agent_id))

    def person_event_ids(self, agent_id, *, categories=None):
        """Current-turn recorded movements, roles, occupations and labor status."""
        events = self._person_flow_events.get(str(agent_id), ())
        return [event_id for event_id in events if categories is None
                or self._person_event_classes.get(event_id) in categories]

    def temporary_activity_event_id(self, agent_id):
        return self._turn_temporary_activity_events.get(str(agent_id))

    def latest_metric_calculation_event_id(self, metric_id, subject):
        """Return the latest current-turn calculation for an exact subject."""
        key = (metric_id, _subject_key(subject))
        return self._latest_calculation_event_ids.get(key)

    def latest_metric_event_id(self, metric_id, subject):
        """Return the latest current-turn record for an exact metric subject."""
        key = (metric_id, _subject_key(subject))
        return self._latest_metric_event_ids.get(key)

    def turn_tile_production_event_id(self, tile_id, good_name):
        """Return the current-turn aggregate production event for a tile good."""
        return self._turn_tile_production_events.get((str(tile_id), str(good_name)))

    def recent_private_grain_purchase_events(self, agent_id, *, before_turn=None,
                                             limit=8):
        """Return recent candidate inventory sources; this does not allocate consumed units."""
        matches = [dict(row) for row in self._recent_private_grain_purchase_events
                   if row['agent_id'] == str(agent_id)
                   and (before_turn is None or row['turn'] <= int(before_turn))]
        limit = max(0, int(limit))
        return matches[-limit:] if limit else []

    def snapshot(self, clock, *, subject, metric_id, unit, before, after):
        key = (metric_id, _subject_key(subject))
        explained = (self.write_error is None and key in self._calculated_values
                     and self._calculated_values[key] == after)
        if metric_id == 'goods.price':
            verified, closing = self._stock_closures.get(key, (False, None))
            explained = explained and verified and closing == after
        source_event_id = self._calculated_value_sources.get(key) if explained else None
        explained = explained and source_event_id is not None
        if (self._compact_writer.version >= 4 and self._active_turn == boundary(clock)
                and subject.get('type') in ('tile', 'nation') and isinstance(metric_id, str)
                and 'id' in subject
                and metric_id != 'finance.treasury_flow'):
            # Closing observations cannot be trades/decisions/person events.
            # Avoid the general emitter's replay and lifecycle dispatch while
            # retaining its IDs, publication failures and source caches exactly.
            sequence = clock['next']; clock['next'] += 1
            event_id = self.identity_prefix + ':' + str(sequence)
            prepared = (getattr(self, '_direct_templates', False) and self._compact_writer.sparse
                        and ((type(before) in (str, int, float, bool) and _same(before, after))
                             or (self._compact_writer.version == 5 and before is None
                                 and type(after) in (str,int,float,bool))))
            if prepared:
                fields = dict(subject=subject, metric_id=metric_id, value_after=after, **{'@source': source_event_id})
                if unit is not None: fields['unit'] = unit
                row = self._prepare(clock, sequence, BASELINE_RULE if before is None else COVERAGE_RULE, fields)
            else:
                row = {'schema_version': SCHEMA_VERSION, 'run_id': self.run_id, 'branch_id': self.branch_id,
                   'event_id': event_id, 'sequence': sequence, 'turn': clock.get('turn', 0),
                   'epoch': clock.get('epoch', 0), 'phase': clock.get('phase', 'unknown'),
                   'kind': 'metric_snapshot', 'record_class': 'observation', 'subject': subject,
                   'metric_id': metric_id, 'inputs': {'source_event_id': source_event_id},
                   'cause_event_ids': [source_event_id] if source_event_id else [],
                   'confidence': 'exact' if explained else 'unknown',
                   'explanation_status': 'calculation_recorded' if explained else 'source_missing'}
                if before is not None: row['value_before'] = before
                if after is not None: row['value_after'] = after
                if unit is not None: row['unit'] = unit
                if isinstance(before, (int, float)) and isinstance(after, (int, float)): row['delta'] = after - before
            try:
                if not (prepared and self._compact_writer.version == 5): self._append(row)
            except OSError as error: self.write_error = str(error)
            else:
                self._latest_metric_event_ids[key] = event_id
                if prepared and self._compact_writer.version == 5: self._known_event_ids.add_virtual(event_id)
                else: self._known_event_ids.add(event_id)
                if metric_id == 'goods.price' and subject.get('type') == 'tile' and subject.get('good') is not None:
                    self._latest_reference_price_events[(str(subject.get('id')), str(subject['good']))] = event_id
                if metric_id == 'living.cost_of_living' and subject.get('type') == 'tile':
                    self._turn_living_cost_events[str(subject.get('id'))] = event_id
            self.recent.append(row)
        else:
            event_id = self.emit(clock, kind='metric_snapshot', record_class='observation',
                             subject=subject, metric_id=metric_id, unit=unit,
                             before=before, after=after,
                             inputs={'source_event_id': source_event_id},
                             cause_event_ids=[source_event_id] if source_event_id else [],
                             confidence='exact' if explained else 'unknown',
                             explanation_status='calculation_recorded' if explained else
                             'source_missing')
        if before is not None and before != after and not explained:
            self.emit(clock, kind='unexplained_change', record_class='audit',
                      subject=subject, metric_id=metric_id, unit=unit,
                      before=before, after=after, source='metric_catalog')
        return event_id

    def price_bridge(self, clock, *, subject, before, after, unit):
        """Reconcile ordered displayed-price writes within the current turn."""
        mutations = self._price_mutations.get((subject['id'], subject['good']), ())
        if (getattr(self, '_direct_templates', False) and self._compact_writer.version >= 4
                and self._active_turn == boundary(clock) and not mutations and self.write_error is None
                and type(before) in (int, float) and _same(before, after)):
            sequence = clock['next']; clock['next'] += 1
            return self._append_certificate(clock, sequence, PRICE_IDLE_RULE, subject,
                                            'goods.price', unit, after)
        steps = []
        current = before
        gaps = []
        for row in mutations:
            opening = row.get('value_before')
            closing = row.get('value_after')
            if row.get('formula_replay', {}).get('matches') is False:
                gaps.append({'event_id': row['event_id'],
                             'reason': 'formula_replay_mismatch'})
            if current is not None and opening != current:
                gaps.append({'event_id': row['event_id'], 'expected_opening': current,
                             'recorded_opening': opening})
            if opening is not None and closing is not None:
                steps.append({'event_id': row['event_id'], 'kind': row['kind'],
                              'before': opening, 'after': closing,
                              'difference': closing - opening})
            current = closing
        if current != after:
            gaps.append({'expected_closing': after, 'recorded_closing': current})
        reconciled = not gaps and self.write_error is None
        change = after - before if before is not None else None
        bridge_id = self.emit(clock, kind='price_bridge', record_class='audit',
                         subject=subject, metric_id='goods.price', unit=unit,
                         before=before, after=after,
                         confidence='exact' if reconciled else 'unknown',
                         explanation_status='ordered_writes_reconciled' if reconciled
                         else 'mutation_chain_incomplete',
                         inputs={'steps': steps, 'gaps': gaps,
                                 'absolute_change': change,
                                 'percent_change': 100 * change / before
                                 if change is not None and before != 0 else None},
                         cause_event_ids=[row['event_id'] for row in mutations])
        if reconciled and self.write_error is None:
            self._calculated_value_sources[('goods.price', _subject_key(subject))] = bridge_id
        return bridge_id

    def checkpoint(self, clock):
        """Close the complete prefix with its versioned digest and logical count."""
        self.publish()
        event_id = self.emit(clock, kind='turn_checkpoint', record_class='audit',
                             phase='checkpoint', count_before=self.count,
                             sha256_before=self.digest,
                             **({'digest_scope':self._compact_writer.digest_scope} if self._compact_writer.version >= 4 else {}),
                             **({'event_count_before':self.event_count} if self._compact_writer.version == 5 else {}))
        self.publish()
        return event_id


    def query(self, *, turn=None, subject=None, metric_id=None, kind=None,
              event_id=None, offset=0, limit=100, boundary=None):
        from trace_index import TraceIndex
        self.publish()
        result = TraceIndex(self.path).query(
            boundary=self._compact_writer.end_offset if boundary is None else boundary,
            turn=turn,subject=subject,metric_id=metric_id,kind=kind,
            event_id=event_id,offset=offset,limit=limit)
        result['write_error'] = self.write_error
        return result


def verify(path):
    """Validate typed JSON and every complete turn checkpoint."""
    digest = '0' * 64
    count = 0
    checkpoints = 0
    event_records = coverage_groups = virtual_samples = 0
    from trace_state_coverage import expanded_count
    for record in iter_storage_records(path):
        row = record.row if record.row is not None else json.loads(record.payload)
        if row.get('kind') == 'turn_checkpoint':
            if (row.get('count_before') != count or row.get('sha256_before') != record.digest_before
                    or (record.digest_scope in (PACKED_DIGEST,COVERAGE_DIGEST) and row.get('digest_scope') != record.digest_scope)
                    or (record.digest_scope == COVERAGE_DIGEST and row.get('event_count_before') != event_records)):
                raise ValueError(f'broken checkpoint at line {count + 1}')
            checkpoints += 1
        digest = record.digest_after
        count += expanded_count(row); event_records += 1
        if row.get('kind') == 'state_coverage':
            coverage_groups += 1; virtual_samples += expanded_count(row)
    return {'rows':count,'checkpoints':checkpoints,'sha256':digest,
            'event_records':event_records,'coverage_groups':coverage_groups,'virtual_samples':virtual_samples}


def emit(region, **kwargs):
    """Write at the authoritative mutation point, if tracing is enabled."""
    clock = getattr(region, '_collective_trace_clock', None)
    recorder = getattr(region, '_run_trace', None)
    if clock is not None and recorder is not None:
        return recorder.emit(clock, **kwargs)
    return None


def _install_native_dispatch():
    from native_acceleration import backend
    native = backend()
    if native is not None:
        from functools import partial, update_wrapper
        # Preserve the public keyword-region fallback without allocating a
        # second keyword dictionary on the ordinary positional-region path.
        return update_wrapper(partial(native.dispatch, emit), emit)
    return emit


emit = _install_native_dispatch()
