module github.com/wow-look-at-my/reference-img-fmt/go

go 1.26

require (
	github.com/stretchr/testify v1.11.1
	github.com/wow-look-at-my/bin-file-fmt/go v0.0.0 // go-toolchain:branch=master
	github.com/wow-look-at-my/go-containers v0.0.0 // go-toolchain:branch=master
)

require (
	github.com/davecgh/go-spew v1.1.1 // indirect
	github.com/klauspost/compress v1.19.1 // indirect
	github.com/pierrec/lz4/v4 v4.1.27 // indirect
	github.com/pmezard/go-difflib v1.0.0 // indirect
	gopkg.in/yaml.v3 v3.0.1 // indirect
)

godebug requires-go-toolchain=1 // upstream go cannot build this module: run go-toolchain
