# The Perl binding: perl5.c again, as the XS module Ugly (auto/Ugly/Ugly.so,
# loaded by lib/Ugly.pm), for use Ugly from a plain perl program. It doesn't
# link libperl: its perl symbols come from the host perl, which exports them.

# Installed in perl's site (or vendor) arch directory, moved under the
# prefix: in @INC when the prefix is /usr/local (or /usr), else PERL5LIB.
perl_site_dir = run_command(perl_prog, '-MConfig', '-e', '''
  my $p = shift;
  if ($p eq $Config{vendorprefixexp}){ print $Config{installvendorarch} ; exit }
  my $d = $Config{installsitearch} ;
  $d =~ s/^\Q$Config{siteprefixexp}\E/$p/ or $d = "$p/lib/perl5" ;
  print $d''', get_option('prefix'), check: true).stdout().strip()
install_data('lib/Ugly.pm', install_dir: perl_site_dir)
subdir('auto/Ugly')
binding_dirs += { 'perl5': meson.current_build_dir() }
perl_binding_lib = meson.current_source_dir() / 'lib'
