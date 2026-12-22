# bash completion for ecc2

_ecc2()
{
	local cur prev words cword
	_init_completion || return

	local cmd=""
	local i
	for ((i = 1; i < cword; i++)); do
		case "${words[i]}" in
			create|c|verify|v|repair|r|info|i)
				cmd="${words[i]}"
				break
				;;
		esac
	done

	case "$prev" in
		-s|--block-size)
			COMPREPLY=($(compgen -W '4096 8192 16k 32k 64k 128k 256k 1m' -- "$cur"))
			return
			;;
		-c|--bit-count)
			COMPREPLY=($(compgen -W '16 32 64 128 256' -- "$cur"))
			return
			;;
		-t|--threads)
			COMPREPLY=($(compgen -W '0 1 2 4 8 16' -- "$cur"))
			return
			;;
		-o|--output)
			_filedir
			return
			;;
	esac

	if [[ -z "$cmd" ]]; then
		if [[ $cur == -* ]]; then
			COMPREPLY=($(compgen -W '--verbose --quiet --help --version' -- "$cur"))
		else
			COMPREPLY=($(compgen -W 'create c verify v repair r info i' -- "$cur"))
		fi
		return
	fi

	if [[ $cur == -* ]]; then
		case "$cmd" in
			create|c)
				COMPREPLY=($(compgen -W '-s --block-size -c --bit-count -t --threads -o --output -v --verbose -q --quiet -h --help --version' -- "$cur"))
				;;
			verify|v)
				COMPREPLY=($(compgen -W '-t --threads -v --verbose -q --quiet -h --help --version' -- "$cur"))
				;;
			repair|r)
				COMPREPLY=($(compgen -W '-i --inplace -f --force -t --threads -v --verbose -q --quiet -h --help --version' -- "$cur"))
				;;
			info|i)
				COMPREPLY=($(compgen -W '-v --verbose -q --quiet -h --help --version' -- "$cur"))
				;;
		esac
		return
	fi

	case "$cmd" in
		verify|v|repair|r|info|i)
			_filedir ecc2
			;;
		*)
			_filedir
			;;
	esac
}

complete -F _ecc2 ecc2
