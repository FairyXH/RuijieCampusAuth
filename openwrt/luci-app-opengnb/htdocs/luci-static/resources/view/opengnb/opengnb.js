'use strict';
'require view';
'require form';
'require fs';
'require poll';
'require uci';

return view.extend({
	load: function() {
		return Promise.all([
			uci.load('opengnb'),
			fs.exec('/usr/sbin/opengnb-status').catch(function() {
				return { stdout: '{}' };
			})
		]);
	},

	render: function(data) {
		var status = {};
		try {
			status = JSON.parse(data[1].stdout || '{}');
		} catch (e) {}

		var m = new form.Map('opengnb', _('OpenGNB'),
			_('Decentralized peer-to-peer virtual LAN. Index nodes only exchange addresses; data flows directly between nodes. Lite mode maps node id 1001 to 10.1.0.1/16 and 1002 to 10.1.0.2/16.'));

		var s = m.section(form.NamedSection, 'main', 'opengnb', _('Settings'));
		s.anonymous = true;

		var o = s.option(form.Flag, 'enabled', _('Enable'));
		o.rmempty = false;

		o = s.option(form.Value, 'nodeid', _('Node ID'),
			_('Integer node id. Lite mode maps 1001 to 10.1.0.1 and 1002 to 10.1.0.2.'));
		o.datatype = 'range(1,4294967294)';
		o.rmempty = false;

		o = s.option(form.Value, 'passcode', _('Passcode'),
			_('8 hexadecimal characters. Nodes with the same index and passcode join the same virtual network; do not use a trivial value.'));
		o.password = true;

		o = s.option(form.Value, 'ifname', _('Interface name'), _('Default gnb_tun.'));
		o.placeholder = 'gnb_tun';

		o = s.option(form.Flag, 'multi_socket', _('Multi-socket'),
			_('Improves NAT traversal.'));
		o.default = '1';

		o = s.option(form.Flag, 'ipv4_only', _('IPv4 only'));
		o.default = '1';

		o = s.option(form.DynamicList, 'index', _('Index nodes'),
			_('One ip/port per entry, for example 101.32.178.3/9001.'));

		o = s.option(form.DynamicList, 'route', _('Peer LAN routes'),
			_('One CIDR|via per entry, for example 10.0.1.0/24|10.1.0.2.'));

		function td(id, value) {
			return E('td', { 'class': 'td', 'id': id }, value);
		}

		function tr(label, value) {
			return E('tr', { 'class': 'tr' }, [
				E('td', { 'class': 'td', 'width': '30%' }, label),
				value
			]);
		}

		var st = E('div', { 'class': 'cbi-section' }, [
			E('h3', {}, _('Status')),
			E('table', { 'class': 'table' }, [
				tr(_('Service'), td('gnb-state', status.running ? _('Running') : _('Stopped'))),
				tr(_('Node ID'), td('gnb-node', status.nodeid || '-')),
				tr(_('Interface'), td('gnb-iface', status.iface || '-')),
				tr(_('Address'), td('gnb-addr', status.addr || '-'))
			])
		]);

		poll.add(function() {
			return fs.exec('/usr/sbin/opengnb-status').then(function(r) {
				var s = {};
				try {
					s = JSON.parse(r.stdout || '{}');
				} catch (e) {}
				var set = function(id, v) {
					var el = document.getElementById(id);
					if (el)
						el.textContent = v;
				};
				set('gnb-state', s.running ? _('Running') : _('Stopped'));
				set('gnb-node', s.nodeid || '-');
				set('gnb-iface', s.iface || '-');
				set('gnb-addr', s.addr || '-');
			}).catch(function() {});
		}, 5);

		return m.render().then(function(mapNode) {
			return E('div', {}, [st, mapNode]);
		});
	}
});
