'use strict';
'require view';
'require form';
'require fs';
'require poll';
'require uci';

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('netalive'),
			fs.exec('/usr/sbin/netalive', [ 'interfaces', '--json' ])
				.catch(function() { return { stdout: '[]' }; })
		]);
	},

	render: function(data) {
		var interfaces = [];
		try {
			interfaces = JSON.parse(data[1].stdout || '[]');
		} catch (e) {}

		var stateLabels = {
			watch: _('Watching for idle'),
			probing: _('Probing sources'),
			active: _('Keeping alive'),
			cooldown: _('Yielded (cooldown)'),
			backoff: _('Backing off'),
			noegress: _('No egress interface'),
			error: _('Error'),
			disabled: _('Disabled')
		};

		function stateBadge(state) {
			var map = {
				active: 'cbi-button-success',
				error: 'cbi-button-negative',
				probing: 'cbi-button-action',
				cooldown: 'cbi-button-reset'
			};
			return E('span', {
				'class': 'btn ' + (map[state] || ''),
				'style': 'cursor:default'
			}, stateLabels[state] || state || '-');
		}

		function cell(id) {
			return E('td', { 'class': 'td', 'id': id }, '-');
		}

		function row(label, node) {
			return E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td', 'width': '30%' }, label),
				node
			]);
		}

		var stateCell = cell('na-state');
		var messageCell = cell('na-message');
		var otherCell = cell('na-other');
		var ratesCell = cell('na-rates');
		var downCell = cell('na-down');
		var upCell = cell('na-up');
		var totalsCell = cell('na-totals');
		var yieldCell = cell('na-yield');
		var warnCell = cell('na-warn');

		var summary = E('table', { 'class': 'table' }, [
			row(_('State'), stateCell),
			row(_('Message'), messageCell),
			row(_('Other traffic / idle threshold'), otherCell),
			row(_('Live rates (self up/down, other up/down)'), ratesCell),
			row(_('Current download source'), downCell),
			row(_('Current upload source'), upCell),
			row(_('Totals'), totalsCell),
			row(_('Last yield'), yieldCell),
			row(_('Warnings'), warnCell)
		]);

		poll.add(function() {
			return fs.read('/var/run/netalive/status.json')
				.then(function(content) {
					var s = {};
					try {
						s = JSON.parse(content);
					} catch (e) {
						return;
					}

					stateCell.innerHTML = '';
					stateCell.appendChild(stateBadge(s.state));
					messageCell.textContent = s.message || '-';
					otherCell.textContent = '%.2f / %.1f Mbps'.format(
						(s.other_combined_bps || 0) / 1e6,
						(s.idle_threshold_bps || 0) / 1e6);
					ratesCell.textContent = '%.2f / %.2f  |  %.2f / %.2f Mbps'.format(
						(s.rates || {}).self_tx / 1e6 || 0,
						(s.rates || {}).self_rx / 1e6 || 0,
						(s.rates || {}).other_tx / 1e6 || 0,
						(s.rates || {}).other_rx / 1e6 || 0);
					downCell.textContent = s.streams && s.streams.down ?
						'%s (%.2f Mbps)'.format(s.streams.down.name, (s.streams.down.achieved_bps || 0) / 1e6) : '-';
					upCell.textContent = s.streams && s.streams.up ?
						'%s (%.2f Mbps)'.format(s.streams.up.name, (s.streams.up.achieved_bps || 0) / 1e6) : '-';
					var t = s.totals || {};
					totalsCell.textContent = _('↑ %s / ↓ %s, %d sessions, %d yields').format(
						'%.1f MiB'.format((t.tx_bytes || 0) / 1048576),
						'%.1f MiB'.format((t.rx_bytes || 0) / 1048576),
						t.sessions || 0, t.yields || 0);
					yieldCell.textContent = s.last_yield ?
						'%s (%s)'.format(s.last_yield.time, s.last_yield.reason) : '-';
					var warnings = [];
					if (s.accounting_ok === false)
						warnings.push(_('Accounting table error, no traffic is generated'));
					if (s.flow_offloading)
						warnings.push(_('firewall flow_offloading is on and skews the busy detection'));
					warnCell.textContent = warnings.length ? warnings.join('; ') : '-';
				})
				.catch(function() {});
		}, 3);

		var m = new form.Map('netalive', _('Network keep-alive'),
			_('Generates capped dummy traffic only while other devices are idle, ' +
			  'so the campus network never sees an idle line. Changes apply ' +
			  'within seconds; no service restart needed.'));

		var s = m.section(form.NamedSection, 'main', 'netalive', _('Basic settings'));
		s.anonymous = true;

		var o = s.option(form.Flag, 'enabled', _('Enable keep-alive'));
		o.default = '0';
		o.rmempty = false;

		o = s.option(form.Value, 'idle', _('Idle threshold (Mbps)'),
			_('When combined non-self traffic stays below this, the line counts as idle.'));
		o.datatype = 'ufloat';
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Value, 'keep_down', _('Download keep rate (Mbps)'),
			_('Hard rate cap of generated download traffic.'));
		o.datatype = 'ufloat';
		o.default = '2';
		o.rmempty = false;

		o = s.option(form.Value, 'keep_up', _('Upload keep rate (Mbps)'),
			_('Hard rate cap of generated upload traffic.'));
		o.datatype = 'ufloat';
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Flag, 'enable_down', _('Enable download'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.Flag, 'enable_up', _('Enable upload'));
		o.default = '1';
		o.rmempty = false;

		o = s.option(form.MultiValue, 'egress', _('Egress interfaces'),
			_('Accounting and traffic generation follow these logical interfaces ' +
			  '(or raw devices). The USB tether rebind is picked up automatically.'));
		interfaces.forEach(function(item) {
			var value = item.name || item.device;
			var label = (item.name && item.name !== item.device) ?
				'%s (%s)'.format(item.name, item.device) : item.device;
			o.value(value, label);
		});
		o.default = 'wan';
		o.rmempty = false;

		// form.Map.render() may resolve to its DOM node asynchronously
		// (pending save/apply round-trip); embedding the pending value
		// directly into E() prints "[object Promise]", so resolve first.
		return Promise.resolve(m.render()).then(function(formNode) {
			return E('div', {}, [
				E('div', { 'class': 'cbi-map-descr' }, [
					_('Live status') ]),
				summary,
				formNode
			]);
		});
	}
});
