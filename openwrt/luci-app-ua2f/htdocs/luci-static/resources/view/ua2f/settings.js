'use strict';
'require view';
'require form';
'require fs';

return view.extend({
	render: function() {
		var m, s, o;

		m = new form.Map('ua2f', _('UA2F'),
			_('Rewrites the HTTP User-Agent and the TLS ClientHello SNI of forwarded traffic in the kernel. ' +
			  'This is a campus-network disguise: it is off by default and does nothing while disabled.'));

		s = m.section(form.NamedSection, 'enabled', 'ua2f', _('Service'));
		s.anonymous = true;
		s.addremove = false;

		o = s.option(form.Flag, 'enabled', _('Enable UA2F'));
		o.rmempty = false;
		o.default = '0';

		s = m.section(form.NamedSection, 'main', 'ua2f', _('Rewrite'));
		s.anonymous = true;

		o = s.option(form.ListValue, 'mode', _('Backend'));
		o.value('NFQUEUE', _('NFQUEUE (kernel queue)'));
		o.default = 'NFQUEUE';
		o.description = _('Only NFQUEUE is supported by this build.');

		o = s.option(form.Value, 'custom_ua', _('Replacement User-Agent'));
		o.placeholder = 'Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36';
		o.rmempty = true;
		o.description = _('Leave empty to use the built-in string.');

		s = m.section(form.NamedSection, 'firewall', 'ua2f', _('Hook points'));
		s.anonymous = true;

		o = s.option(form.Flag, 'handle_fw', _('Plain HTTP (port 80)'));
		o.default = '1';
		o = s.option(form.Flag, 'handle_tls', _('TLS ClientHello (port 443)'));
		o.default = '1';
		o = s.option(form.Flag, 'handle_intranet', _('Intranet destinations'));
		o.default = '1';
		o.description = _('Campus portals and intranet sites are usually checked as well.');

		m.handleSaveApply = function(ev) {
			return form.Map.prototype.handleSaveApply.call(this, ev).then(function() {
				return fs.exec('/etc/init.d/ua2f', [ 'restart' ]).catch(function() {});
			});
		};

		return m.render();
	}
});
